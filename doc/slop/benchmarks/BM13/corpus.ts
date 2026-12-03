// Builds LIST for the tokenizers: up to PER_LANG tracked files per language
// (as the daemon's detect_lang() decides it) from the git repositories given,
// each of 200 to 300,000 bytes of valid UTF-8.  The sample is reproducible
// for the same checkouts.  LIST rows: lang \t path \t out_name.
// Usage: node corpus.ts PER_LANG REPO... > LIST
import { execFileSync } from "node:child_process";
import { readFileSync, statSync } from "node:fs";
import { createHash } from "node:crypto";
import { detect_lang } from "../../../../tools/tig-syntax-filter/src/lang_map.ts";

const [per_lang_arg, ...repos] = process.argv.slice(2);
const per_lang = Number(per_lang_arg);
const by_lang = new Map<string, { key: string, path: string }[]>();
for (const repo of repos) {
	let files: string[];
	try {
		files = execFileSync("git", ["-C", repo, "ls-files", "-z"], { encoding: "utf8", maxBuffer: 1 << 30 }).split("\0").filter(Boolean);
	} catch {
		continue;
	}
	for (const rel of files) {
		const path = `${repo}/${rel}`;
		if (/[\t\n]/.test(path)) {
			continue;
		}
		let size: number;
		try {
			const st = statSync(path);
			if (!st.isFile()) {
				continue;
			}
			size = st.size;
		} catch {
			continue;
		}
		if (size < 200 || size > 300_000) {
			continue;
		}
		// Cheap pre-filter by name; the first line is read only for candidates.
		let lang = detect_lang(rel, null);
		if (lang === null && !/\.[^/]*$/.test(rel.slice(rel.lastIndexOf("/") + 1))) {
			const head = readFileSync(path).subarray(0, 200).toString("utf8");
			lang = detect_lang(rel, head.split("\n")[0]!.replace(/^﻿/, ""));
		}
		if (lang === null) {
			continue;
		}
		const key = createHash("sha1").update(path).digest("hex");
		let list = by_lang.get(lang);
		if (list === undefined) {
			by_lang.set(lang, list = []);
		}
		list.push({ key, path });
	}
}
const decoder = new TextDecoder("utf-8", { fatal: true });
for (const [lang, list] of [...by_lang].sort()) {
	// A pseudo-random, reproducible sample.
	list.sort((a, b) => (a.key < b.key ? -1 : 1));
	let taken = 0;
	for (const { key, path } of list) {
		if (taken >= per_lang) {
			break;
		}
		try {
			decoder.decode(readFileSync(path));
		} catch {
			continue;
		}
		console.log(`${lang}\t${path}\t${lang}__${key.slice(0, 12)}`);
		taken++;
	}
}
