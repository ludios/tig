// Tokenizes files as the daemon's src/highlight.ts does (shiki at the
// vscode-textmate level, Oniguruma WASM), and writes OUTDIR/OUT_NAME.jsonl
// with one JSON line per source line: [[utf16_start, "#color", font_style],
// ...] with equal neighbours merged, null for an over-long line that is not
// tokenized, or "timeout" for a line that hit the time limit.  Also writes
// OUTDIR/summary.tsv: lang, path, lines, milliseconds, timeouts.
// Usage: node shiki_tok.ts ASSETS LIST OUTDIR      (LIST: lang \t path \t out_name)
// Environment: LINE_MS (default 500; 0 for none), KEEP (keep every line's state).
import { readFile, writeFile } from "node:fs/promises";
import { import_from_filter, resolve_from_filter } from "./from_filter.ts";

const { createHighlighter } = await import_from_filter("shiki");
const { INITIAL, EncodedTokenMetadata } = await import_from_filter("shiki/textmate");
const { createOnigurumaEngine } = await import_from_filter("shiki/engine/oniguruma");

const MAX_LINE_CHARS = 20000;
const LINE_TIME_LIMIT_MS = Number(process.env.LINE_MS ?? 500);
const [assets, list_path, outdir] = process.argv.slice(2);

const theme = JSON.parse(await readFile(`${assets}/themes/one-monokai.json`, "utf8"));
theme.name = "one-monokai";
const highlighter = await createHighlighter({
	themes: [theme],
	langs: [],
	engine: createOnigurumaEngine(readFile(resolve_from_filter("shiki/onig.wasm"))),
});
const color_map: string[] = highlighter.setTheme("one-monokai").colorMap;

async function load(lang: string): Promise<void> {
	if (lang === "template-toolkit") {
		const tt2 = JSON.parse(await readFile(`${assets}/grammars/template-toolkit-directives.json`, "utf8"));
		const html = JSON.parse(await readFile(`${assets}/grammars/template-toolkit.json`, "utf8"));
		await highlighter.loadLanguage("css", "javascript", tt2, html);
	} else {
		await highlighter.loadLanguage(lang);
	}
}

const rows = (await readFile(list_path!, "utf8")).split("\n").filter(Boolean).map((row) => row.split("\t"));
// In shiki, a grammar loaded later can rebuild an earlier one (and add
// injections to it).  Load everything first, so that every file runs under
// the grammars that dump.ts wrote.
for (const lang of new Set(rows.map((row) => row[0]!))) {
	await load(lang);
}
const summary: string[] = [];
const kept: unknown[] = [];
for (const [lang, path, out_name] of rows) {
	const grammar = highlighter.getLanguage(lang!);
	const text = (await readFile(path!, "utf8")).replace(/^﻿/, "");
	const lines = text.split("\n");
	if (lines.at(-1) === "") {
		lines.pop();
	}
	const out: string[] = [];
	let state = INITIAL;
	let timeouts = 0;
	const begin = performance.now();
	for (const raw of lines) {
		const line = raw.replace(/\r+$/, "");
		if (line.length >= MAX_LINE_CHARS) {
			out.push("null");
			continue;
		}
		const result = grammar.tokenizeLine2(line, state, LINE_TIME_LIMIT_MS);
		if (result.stoppedEarly) {
			timeouts++;
			out.push('"timeout"');
			continue;
		}
		state = result.ruleStack;
		if (process.env.KEEP) {
			kept.push(state);
		}
		const tokens = result.tokens;
		const pieces: [number, string, number][] = [];
		const count = tokens.length / 2;
		for (let i = 0; i < count; i++) {
			const start = tokens[2 * i]!;
			const next = i + 1 < count ? tokens[2 * i + 2]! : line.length;
			if (start === next) {
				continue;
			}
			const metadata = tokens[2 * i + 1]!;
			const color = color_map[EncodedTokenMetadata.getForeground(metadata)]!.toLowerCase();
			const font = EncodedTokenMetadata.getFontStyle(metadata);
			const last = pieces.at(-1);
			if (last === undefined || last[1] !== color || last[2] !== font) {
				pieces.push([start, color, font]);
			}
		}
		out.push(JSON.stringify(pieces));
	}
	const ms = performance.now() - begin;
	summary.push([lang, path, lines.length, ms.toFixed(1), timeouts].join("\t"));
	await writeFile(`${outdir}/${out_name}.jsonl`, out.join("\n") + "\n");
}
await writeFile(`${outdir}/summary.tsv`, summary.join("\n") + "\n");
// Peak resident set size, as the VmHWM that the Rust tools print.
console.error(`peak_rss_kb=${process.resourceUsage().maxRSS}`);
