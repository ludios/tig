/**
 * git.ts blob fetching: rejecting an oversized blob without disturbing
 * other requests, recovering after idle shedding, sharing concurrent
 * fetches of one blob, and noticing another repository at the same path.
 */

import { describe, it, expect, beforeAll, afterAll } from "vitest";
import { execFileSync } from "node:child_process";
import { mkdir, mkdtemp, rm, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { cat_blob, content_identity, has_textconv, recheck_repo, shed_git_state, MAX_BLOB_BYTES } from "../src/git.ts";

let repo: string;
let big_oid: string;
let small_oid: string;

beforeAll(async () => {
	repo = await mkdtemp(join(tmpdir(), "tig-syntax-git-test-"));
	execFileSync("git", ["-C", repo, "init", "-q"]);
	await writeFile(join(repo, "big.bin"), Buffer.alloc(MAX_BLOB_BYTES + 1, 0x61));
	await writeFile(join(repo, "small.txt"), "hello blob\n");
	big_oid = execFileSync("git", ["-C", repo, "hash-object", "-w", "big.bin"],
		{ cwd: repo, encoding: "utf8" }).trim();
	small_oid = execFileSync("git", ["-C", repo, "hash-object", "-w", "small.txt"],
		{ cwd: repo, encoding: "utf8" }).trim();
}, 60000);

afterAll(async () => {
	await rm(repo, { recursive: true, force: true });
});

describe("cat_blob batching", () => {
	it("rejects an oversized blob without disrupting other requests", async () => {
		const [big, small] = await Promise.all([
			cat_blob(repo, big_oid),
			cat_blob(repo, small_oid),
		]);
		expect(big).toBeNull();
		expect(small).not.toBeNull();
		expect(small!.content.toString("utf8")).toBe("hello blob\n");
		// Requests after the rejection still resolve, abbreviated ones
		// included.
		const again = await cat_blob(repo, small_oid.slice(0, 12));
		expect(again).not.toBeNull();
		expect(again!.content.toString("utf8")).toBe("hello blob\n");
		expect(again!.identity).toBe(content_identity(again!.content));
		expect(again!.identity).toBe(small!.identity);
	});

	it("recovers transparently after idle shedding", async () => {
		shed_git_state();
		const blob = await cat_blob(repo, small_oid);
		expect(blob).not.toBeNull();
		expect(blob!.content.toString("utf8")).toBe("hello blob\n");
		expect(await has_textconv(repo, "small.txt")).toBe(false);
	});

	it("coalesces concurrent fetches of the same blob", async () => {
		shed_git_state();
		const [a, b] = await Promise.all([
			cat_blob(repo, small_oid),
			cat_blob(repo, small_oid),
		]);
		expect(a).not.toBeNull();
		expect(a).toBe(b);   // literally the same shared result object
	});
});

/** Run git in `dir`; returns its output without the final newline. */
function git(dir: string, args: string[], input = ""): string {
	return execFileSync("git", ["-C", dir, ...args], { encoding: "utf8", input }).trimEnd();
}

/** The text of a blob, as the daemon gets it for a new connection from `dir`. */
async function blob_text(dir: string, oid: string): Promise<string | undefined> {
	await recheck_repo(dir);
	return (await cat_blob(dir, oid))?.content.toString("utf8");
}

describe("recheck_repo", () => {
	it("notices a repository created anew at the same path", async () => {
		const dir = join(repo, "anew");
		for (const text of ["first", "second"]) {
			await mkdir(dir);
			git(dir, ["init", "-q"]);
			expect(await blob_text(dir, git(dir, ["hash-object", "-w", "--stdin"], text))).toBe(text);
			await rm(dir, { recursive: true });
		}
	});

	it("notices a repository created in place of a linked worktree", async () => {
		const main = join(repo, "main");
		const dir = join(repo, "linked");
		git(repo, ["init", "-q", main]);
		git(main, ["-c", "user.name=a", "-c", "user.email=a@example.com", "commit", "-q", "--allow-empty", "-m", "a"]);
		git(main, ["worktree", "add", "-q", dir]);
		expect(await blob_text(dir, git(dir, ["hash-object", "-w", "--stdin"], "linked"))).toBe("linked");
		await rm(join(dir, ".git"));
		git(dir, ["init", "-q"]);
		expect(await blob_text(dir, git(dir, ["hash-object", "-w", "--stdin"], "own"))).toBe("own");
	});

	it("notices a repository created inside of another, or where there was none", async () => {
		const outside = await mkdtemp(join(tmpdir(), "tig-syntax-git-test-"));
		try {
			for (const top of [repo, outside]) {
				const inner = join(top, "a");
				const dir = join(inner, "b");
				await mkdir(dir, { recursive: true });
				expect(await blob_text(dir, small_oid)).toBe(top === repo ? "hello blob\n" : undefined);
				git(inner, ["init", "-q"]);
				expect(await blob_text(dir, git(dir, ["hash-object", "-w", "--stdin"], "inner"))).toBe("inner");
			}
		} finally {
			await rm(outside, { recursive: true });
		}
	});
});

describe("a worktree of a bare repository", () => {
	it("has its blobs found when safe.bareRepository is explicit", async () => {
		const config_file = join(repo, "gitconfig");
		const bare = join(repo, "bare.git");
		const worktree = join(repo, "worktree");
		const old_global = process.env["GIT_CONFIG_GLOBAL"];
		await writeFile(config_file, "[safe]\n\tbareRepository = explicit\n[user]\n\tname = a\n\temail = a@example.com\n");
		git(repo, ["init", "-q", "--bare", bare]);
		process.env["GIT_CONFIG_GLOBAL"] = config_file;
		try {
			git(repo, [`--git-dir=${bare}`, "worktree", "add", "-q", "--orphan", worktree]);
			const oid = git(worktree, ["hash-object", "-w", "--stdin"], "in a bare repository");
			expect((await cat_blob(worktree, oid))?.content.toString("utf8")).toBe("in a bare repository");
		} finally {
			shed_git_state();
			if (old_global === undefined) {
				delete process.env["GIT_CONFIG_GLOBAL"];
			} else {
				process.env["GIT_CONFIG_GLOBAL"] = old_global;
			}
		}
	});
});
