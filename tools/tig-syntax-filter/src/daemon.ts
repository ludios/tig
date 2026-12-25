/**
 * The tig-syntax highlight daemon: a unix-socket server that accepts a
 * unified diff stream plus repository context and returns the same diff
 * with SGR color injected into hunk line bodies (see process.ts).
 *
 * Wire protocol (client -> daemon):
 *	"TIGSYN1 <cwd_byte_length>\n" <cwd bytes> <raw diff bytes ... EOF>
 * Daemon -> client, a sequence of frames:
 *	"O <consumed_input_bytes> <output_bytes>\n" <output bytes>
 *	"P 0\n", a keepalive probe while the daemon is not reading input:
 *	once the client has half-closed, or while its input is paused.
 *	"E 0\n" on clean end of stream.
 * The client keeps its input spooled, so a daemon crash at any point lets
 * it fall back to emitting the unacknowledged rest raw.
 */

import * as net from "node:net";
import { unlink, mkdir } from "node:fs/promises";
import { homedir } from "node:os";
import { isAbsolute, join, resolve as resolve_path } from "node:path";
import { execFileSync } from "node:child_process";
import { configure, getConsoleSink, getLogger } from "@logtape/logtape";
import { getFileSink } from "@logtape/file";
import { SectionSplitter, type diff_section } from "./diff_parser.ts";
import { config } from "./config.ts";
import { recheck_repo, shed_git_state } from "./git.ts";
import { init_highlighter } from "./highlight.ts";
import { process_section } from "./process.ts";

const logger = getLogger(["tig-syntax", "daemon"]);

/* After IDLE_SHED_MS without connections, drop the cheap-to-rebuild git
 * state (blob and attribute caches, git children) but keep the costly
 * tokenization cache; after IDLE_EXIT_MS, exit. */
const IDLE_SHED_MS = 30 * 60 * 1000;
const IDLE_EXIT_MS = 24 * 60 * 60 * 1000;

/** Unprocessed queued input beyond which a connection's socket pauses
 * (resuming at half); bounds daemon memory against a fast writer. */
const INPUT_QUEUE_BYTES = 8 * 1048576;

/** Interval between keepalives.  It is also how long work for a client that
 * was killed can go on, while the diff that the user moved to waits. */
const HEARTBEAT_MS = 50;

/** Serve one client connection; resolves when the connection is done. */
function handle_connection(socket: net.Socket): Promise<void> {
	return new Promise((resolve) => {
		let cwd: string | null = null;
		let header_buf = Buffer.alloc(0);
		// A section of more than twice the line cap's lines has a side
		// past the cap, so it is worth little to highlight, and each
		// buffered line costs ~150 bytes: sections of very short lines
		// could otherwise take gigabytes.
		const splitter = new SectionSplitter(config.max_section_bytes, 2 * config.max_lines);
		let queue: Promise<void> = Promise.resolve();
		let closed = false;
		let sections_served = 0;
		let queued_bytes = 0;
		let paused = false;
		let ended = false;
		const started = performance.now();

		// A paused or half-closed socket is not read, so only a failed
		// write reveals that the client was killed: send keepalives
		// meanwhile, so that abandoned work stops before its next line.
		// A write still pending fails as well, so none is sent then, and
		// a client that is alive but not reading gets no pile of them.
		let heartbeat: ReturnType<typeof setInterval> | null = null;
		const start_heartbeat = (): void => {
			heartbeat ??= setInterval(() => {
				if (socket.writableLength === 0) {
					socket.write("P 0\n");
				}
			}, HEARTBEAT_MS);
		};
		const stop_heartbeat = (): void => {
			if (heartbeat !== null) {
				clearInterval(heartbeat);
				heartbeat = null;
			}
		};

		/** Resolves once the socket can take more output (or is gone). */
		const drained = (): Promise<void> => new Promise((resolve_drained) => {
			const done = (): void => {
				socket.off("drain", done);
				socket.off("close", done);
				resolve_drained();
			};
			socket.once("drain", done);
			socket.once("close", done);
		});

		const enqueue_sections = (sections: diff_section[]): void => {
			for (const section of sections) {
				queued_bytes += section.byte_length;
				queue = queue.then(async () => {
					if (closed) {
						queued_bytes -= section.byte_length;
						return;
					}
					const output = await process_section(cwd as string, section,
									     () => closed);
					queued_bytes -= section.byte_length;
					if (paused && queued_bytes <= INPUT_QUEUE_BYTES / 2) {
						paused = false;
						socket.resume();
						if (!ended) {
							stop_heartbeat();
						}
					}
					if (closed) {
						return;
					}
					socket.write(`O ${section.byte_length} ${output.length}\n`);
					if (!socket.write(output)) {
						// Output backpressure: a client that stops
						// reading stalls the pipeline here instead of
						// growing the daemon's write queue unboundedly.
						await drained();
					}
					sections_served++;
				});
			}
			if (!paused && queued_bytes > INPUT_QUEUE_BYTES) {
				// Input backpressure: stop reading until the queue
				// shrinks; the client's spool absorbs the difference.
				paused = true;
				socket.pause();
				start_heartbeat();
			}
		};

		socket.on("data", (chunk: Buffer) => {
			if (cwd === null) {
				header_buf = Buffer.concat([header_buf, chunk]);
				const nl = header_buf.indexOf(0x0a);
				if (nl === -1) {
					if (header_buf.length > 4096) {
						socket.destroy();
					}
					return;
				}
				const line = header_buf.subarray(0, nl).toString("utf8");
				const m = /^TIGSYN1 (\d+)$/.exec(line);
				if (m === null) {
					logger.warn("bad handshake: {line}", { line });
					socket.destroy();
					return;
				}
				const cwd_len = parseInt(m[1]!, 10);
				if (header_buf.length < nl + 1 + cwd_len) {
					return;
				}
				cwd = header_buf.subarray(nl + 1, nl + 1 + cwd_len).toString("utf8");
				queue = recheck_repo(cwd);
				const rest = header_buf.subarray(nl + 1 + cwd_len);
				header_buf = Buffer.alloc(0);
				if (rest.length > 0) {
					enqueue_sections(splitter.feed(rest));
				}
				return;
			}
			enqueue_sections(splitter.feed(chunk));
		});

		socket.on("end", () => {
			if (cwd !== null) {
				enqueue_sections(splitter.finish());
			}
			ended = true;
			start_heartbeat();
			queue = queue.then(() => {
				stop_heartbeat();
				if (!closed) {
					socket.end("E 0\n");
					logger.info("served {sections} sections for {cwd} in {ms}ms", () => ({
						sections: sections_served, cwd,
						ms: Math.round(performance.now() - started),
					}));
				}
			});
		});

		const finish = (): void => {
			stop_heartbeat();
			closed = true;
			resolve();
		};
		socket.on("close", finish);
		socket.on("error", (err) => {
			logger.info("connection error: {err}", () => ({ err: String(err) }));
			finish();
		});
	});
}

/** The unix socket path to listen on: $TIG_SYNTAX_SOCKET, which the
 * client sets when it spawns the daemon (the client alone decides where
 * daemons live, from its environment and the daemon's build id), or null
 * when unset. */
export function socket_path(): string | null {
	const path = process.env["TIG_SYNTAX_SOCKET"];
	return path === undefined || path === "" ? null : path;
}

/** True when another live daemon already listens on `path`. */
function daemon_alive(path: string): Promise<boolean> {
	return new Promise((resolve) => {
		const probe = net.connect(path);
		probe.on("connect", () => {
			probe.destroy();
			resolve(true);
		});
		probe.on("error", () => {
			resolve(false);
		});
	});
}

/** git 2.5x's `git rev-parse --local-env-vars`, for when git cannot say. */
const FALLBACK_REPO_ENV_VARS = [
	"GIT_ALTERNATE_OBJECT_DIRECTORIES", "GIT_CONFIG", "GIT_CONFIG_PARAMETERS",
	"GIT_CONFIG_COUNT", "GIT_OBJECT_DIRECTORY", "GIT_DIR", "GIT_WORK_TREE",
	"GIT_IMPLICIT_WORK_TREE", "GIT_GRAFT_FILE", "GIT_INDEX_FILE",
	"GIT_NO_REPLACE_OBJECTS", "GIT_REPLACE_REF_BASE", "GIT_PREFIX",
	"GIT_SHALLOW_FILE", "GIT_COMMON_DIR",
];

/** The environment variables that select a repository, as the installed
 * git lists them. */
function repo_env_vars(): string[] {
	try {
		return execFileSync("git", ["rev-parse", "--local-env-vars"], { encoding: "utf8" })
			.split("\n").filter((name) => name !== "");
	} catch {
		return FALLBACK_REPO_ENV_VARS;
	}
}

/** Drop what the daemon inherited from whichever client happened to spawn
 * it: every connection names its repository by cwd alone, so e.g. the
 * GIT_WORK_TREE that tig sets when run as a git alias would otherwise
 * point every later request's git commands at that one repository, and
 * the cwd would keep that directory busy for the daemon's lifetime.
 * Relative paths from the environment must be resolved before this. */
function forget_spawning_client(): void {
	for (const name of repo_env_vars()) {
		delete process.env[name];
	}
	process.chdir("/");
}

/**
 * The daemon log's directory under $XDG_STATE_HOME or ~/.local/state, or
 * null without an absolute one.  A relative or empty setting would resolve
 * inside the repository being viewed, where a symlink could send log
 * writes to another file, so it is never used, and neither is a /tmp
 * fallback shared with other users.
 */
function log_dir(): string | null {
	const xdg = process.env["XDG_STATE_HOME"];
	if (xdg !== undefined && isAbsolute(xdg)) {
		return join(xdg, "tig-syntax");
	}
	const home = homedir();
	return isAbsolute(home) ? join(home, ".local", "state", "tig-syntax") : null;
}

/** Listen on `path` with the socket owner-only from the moment it exists
 * (a chmod after listen leaves a window, and the path may be in a
 * world-writable /tmp fallback; the client also checks the peer UID).
 * The bind happens synchronously within listen(), so the umask is
 * restored at once rather than inherited by later git children. */
function listen_private(server: net.Server, path: string, on_listening?: () => void): void {
	const umask = process.umask(0o077);
	try {
		server.listen(path, on_listening);
	} finally {
		process.umask(umask);
	}
}

async function main(): Promise<void> {
	// Relative settings mean the spawning client's cwd, as in the client.
	const socket_setting = socket_path();
	const path = socket_setting === null ? null : resolve_path(socket_setting);
	const logs = log_dir();
	forget_spawning_client();
	if (logs !== null) {
		await mkdir(logs, { recursive: true });
	}
	await configure({
		sinks: {
			// Without a log directory, stderr, which the client points
			// at /dev/null.
			log: logs === null ? getConsoleSink() : getFileSink(join(logs, "daemon.log")),
			console: getConsoleSink(),
		},
		loggers: [
			{ category: ["tig-syntax"], lowestLevel: "info", sinks: ["log"] },
			{ category: ["logtape", "meta"], lowestLevel: "warning", sinks: ["console"] },
		],
	});
	if (path === null) {
		// E.g. a client built before the daemon sources it now runs.
		logger.error("TIG_SYNTAX_SOCKET is not set: the daemon is started by tig-syntax-filter; rebuild it with `make -C client` after updating");
		process.exit(1);
	}

	try {
		await init_highlighter();
	} catch (err) {
		logger.error("cannot load the theme or a grammar: {err}", () => ({ err: String(err) }));
		process.exit(1);
	}

	let active_connections = 0;
	let idle_timer: ReturnType<typeof setTimeout>;
	let shed_timer: ReturnType<typeof setTimeout>;
	const schedule_idle_exit = (): void => {
		clearTimeout(idle_timer);
		clearTimeout(shed_timer);
		shed_timer = setTimeout(() => {
			logger.info("idle for {min} minutes, shedding git state (pid {pid})", {
				min: IDLE_SHED_MS / 60000, pid: process.pid,
			});
			shed_git_state();
		}, IDLE_SHED_MS);
		idle_timer = setTimeout(() => {
			logger.info("idle for {hours} hours, exiting (pid {pid})", {
				hours: IDLE_EXIT_MS / 3600000, pid: process.pid,
			});
			server.close();
			process.exit(0);
		}, IDLE_EXIT_MS);
	};

	// allowHalfOpen: the client half-closes after sending its diff and
	// keeps reading; without this, node would auto-close our write side.
	const server = net.createServer({ allowHalfOpen: true }, (socket) => {
		active_connections++;
		clearTimeout(idle_timer);
		clearTimeout(shed_timer);
		void handle_connection(socket).then(() => {
			active_connections--;
			if (active_connections === 0) {
				schedule_idle_exit();
			}
		});
	});

	server.on("error", async (err: NodeJS.ErrnoException) => {
		if (err.code === "EADDRINUSE") {
			if (await daemon_alive(path)) {
				logger.info("another daemon is live on {path}, exiting", { path });
				process.exit(0);
			}
			// A dead daemon's socket: replace it.  One that cannot be
			// removed (another user's file in a sticky /tmp, a
			// read-only directory) would make listening fail forever.
			try {
				await unlink(path);
			} catch (unlink_err) {
				if ((unlink_err as NodeJS.ErrnoException).code !== "ENOENT") {
					logger.error("cannot replace stale {path}: {err}", () => ({
						path, err: String(unlink_err),
					}));
					process.exit(1);
				}
			}
			listen_private(server, path);
			return;
		}
		logger.error("server error: {err}", () => ({ err: String(err) }));
		process.exit(1);
	});

	listen_private(server, path, () => {
		logger.info("listening on {path} (pid {pid})", { path, pid: process.pid });
		logger.info("budgets: {budget_ms}ms/section, max {max_lines} lines, passthrough over {max_section_bytes} bytes, caches {line_cache_mb}+{blob_cache_mb}MB", config);
		schedule_idle_exit();
	});
}

// start.mjs flushes node's compile cache once this resolves, so main()
// must resolve only after the highlighter is up and listening has begun.
await main();
