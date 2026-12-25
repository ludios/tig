/**
 * A document gets the grammars of the languages that it embeds, even when
 * nothing else has loaded them.
 */

import { describe, it, expect, beforeAll } from "vitest";
import { init_highlighter, ensure_document_langs } from "../src/highlight.ts";
import { highlight_prefix } from "./highlight_prefix.ts";

beforeAll(async () => {
	await init_highlighter();
}, 60000);

describe("languages that a grammar embeds lazily", () => {
	it.each([
		["markdown", "```python\ndef f(x): return 1\n```", "python"],
		["markdown", "```js\nconst x = 1;\n```", "javascript"],
		["markdown", "```c++\nint f() { return 1; }\n```", "cpp"],
		["markdown", "~~~~ Ruby\ndef f = 1\n~~~~", "ruby"],
		["vue", "<script lang=\"ts\">\nconst x: number = 1;\n</script>", "typescript"],
	])("colors code in %s: %j", async (lang, document, code_lang) => {
		const code = document.split("\n")[1]!;
		expect(await ensure_document_langs(lang, document)).toBe(true);
		const embedded = await highlight_prefix(`test|embedded|${document}`, lang, document, 2, null);
		expect(await ensure_document_langs(code_lang, code)).toBe(true);
		const alone = await highlight_prefix(`test|alone|${code}`, code_lang, code, 1, null);
		expect(embedded![1]).toBe(alone![0]);
	}, 60000);

	it("ignores names that are not languages", async () => {
		expect(await ensure_document_langs("markdown", "```no-such-language\nx\n```")).toBe(true);
	}, 60000);
});
