// Writes what the candidates need to tokenize as the daemon's shiki does:
// ASSETS/grammars/NAME.json for every grammar that shiki loads for the
// languages of LIST (and the vendored grammars), and
// ASSETS/themes/one-monokai.json, the daemon's theme with its override.
// Usage: node dump.ts LIST ASSETS
import { mkdir, readFile, rm, writeFile } from "node:fs/promises";
import { FILTER, import_from_filter } from "./from_filter.ts";

const [list_path, assets] = process.argv.slice(2);
const { bundledLanguages } = await import_from_filter("shiki");
// Grammars left from another list would add their injections.
await rm(`${assets}/grammars`, { recursive: true, force: true });
await mkdir(`${assets}/grammars`, { recursive: true });
await mkdir(`${assets}/themes`, { recursive: true });

// A language's module lists the language and the grammars that it embeds
// eagerly.  Writing more than that (all of shiki's grammars) would add
// injections that shiki doesn't apply, e.g. es-tag-html into TypeScript.
const wanted = new Set((await readFile(list_path!, "utf8")).split("\n").filter(Boolean).map((row) => row.split("\t")[0]!));
if (wanted.has("template-toolkit")) {
	// Its grammar includes these two by scope name.
	wanted.add("css").add("javascript");
}
const seen = new Set<string>();
for (const lang of wanted) {
	const loader = bundledLanguages[lang];
	if (loader === undefined) {
		continue;
	}
	for (const registration of (await loader()).default) {
		if (!seen.has(registration.name)) {
			seen.add(registration.name);
			await writeFile(`${assets}/grammars/${registration.name}.json`, JSON.stringify(registration));
		}
	}
}
// As src/vendored_langs.ts registers them.
const vendored: [string, string][] = [
	["TT2.tmLanguage.json", "template-toolkit-directives"],
	["HTML+TT2.tmLanguage.json", "template-toolkit"],
];
for (const [file, name] of vendored) {
	const grammar = JSON.parse(await readFile(new URL(`grammars/${file}`, FILTER), "utf8"));
	await writeFile(`${assets}/grammars/${name}.json`, JSON.stringify({ ...grammar, name }));
	seen.add(name);
}

const theme = JSON.parse(await readFile(new URL("themes/one-monokai.json", FILTER), "utf8"));
// TOKEN_COLOR_OVERRIDES of src/highlight.ts.
theme.tokenColors.find((rule: { name?: string }) => rule.name === "Comment").settings.foreground = "#828c9c";
// One Monokai doesn't set this.  shiki and VS Code then use #bbbbbb for a
// dark theme; irosashi uses #000000.
theme.colors["editor.foreground"] ??= "#bbbbbb";
await writeFile(`${assets}/themes/one-monokai.json`, JSON.stringify(theme));
console.log(`${seen.size} grammars`);
