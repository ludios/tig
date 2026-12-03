# Vendored grammars

`tools/tig-syntax-filter/grammars/` holds grammars that shiki doesn't bundle. `client/Makefile` (DAEMON_INPUTS) and `nix/package.nix` take that directory whole, so a new grammar file needs only:

- a `read_grammar()` call in `read_vendored_langs()` (`src/vendored_langs.ts`), which names the grammar's scope and the languages that it embeds;
- an entry in `extra_langs` (`src/lang_map.ts`) that maps files to the language;
- its license and provenance, next to the grammar.

`init_highlighter()` calls `read_vendored_langs()`, so a grammar file that is missing or doesn't parse as JSON stops the daemon at startup; nix's installCheckPhase catches that, and daemon.log records it. A grammar that fails only when shiki loads it for a file passes that check.

## Template Toolkit (`.tt`)

On 2026-11-28 the user chose to vendor a grammar instead of mapping `.tt` to `html-derivative`, so that the `[% %]` in Hydra's templates (`~/code/system/hydra/subprojects/hydra/root`) get coloured.

- The grammars come from samosad/vscode-template-toolkit at 69e0de43ddc9. That extension, which registers `.tt`, `.tt3` and `.html.tt`, is MIT-licensed. Its plists are byte-identical to Andy Wardley's Textmate-TT-0.02.tar.gz from template-toolkit.org, which doesn't include a license file (the site's footer says GPL or Perl Artistic), so the grammars' own license is unclear. Provenance is in `grammars/template-toolkit.LICENSE`. These grammars aren't textmate/perl-template-toolkit.tmbundle, which is a different grammar, in one file, with scope `text.html.tt`. abw/vscode-tt2-syntax was rejected: it doesn't have a license, and its manifest's `".tt .ttml"` is one string.
- VS Code gives language `tt` the grammar registered last (`TMGrammarFactory.ts`). That is HTML+TT2 (`text.html.tt2`), which includes `source.tt2`, `source.css` and `source.js`, and a dangling but harmless `source.tt`.
- shiki's fork of vscode-textmate can't parse plists, so they were converted once to `grammars/*.tmLanguage.json` with Python's plistlib.
- A deliberate difference from VS Code: with `template: true` in `extra_langs`, a `.tt` file whose first line starts with `#!` takes the language of that line, if `first_line_lang()` finds one (Hydra's `reproduce.tt` is a bash template, so it is shell). Of the 51 `.tt` files in ~/code and ~/cloned, 50 are detected as Template Toolkit, rightly except for 4 Firefox tooltool JSON manifests, and 1 as shell. Rails `.rb.tt` files and T4 files don't exist here, so reviewers' concerns about those were declined.
- Declined: these upstream grammar bugs, which VS Code shares and which rarely occur in Hydra. Patching them would need grammar edits at load time, like `TOKEN_COLOR_OVERRIDES` for the theme.
	- A string ends at an escaped quote (the grammar's `swallow` escapes are ignored).
	- The keyword alternations `\bGET|SET…\b` aren't grouped, so they colour `SET` inside `ASSET_CALLSIGN`.
	- INCLUDE and BLOCK arguments eat a `%]` written without a space before it, and the next lines stay inside the directive.
	- An unquoted `id=` value swallows the attributes after it.
	- `<script-x>` is taken for `<script>`.
	- The grammar knows the directive `RAW_PERL`, but Template Toolkit's is `RAWPERL`.
	- The HTML grammar is an old one, with its quirks.
	- TT inside `<script>` is coloured as JavaScript (9 Hydra files).
- `.tt2` stays unmapped, because the extension doesn't register it.
- Cost: warm tokenization takes 5–28 ms per Hydra file. The first use takes 0.3–0.45 s, mostly to compile the regexes, including JavaScript's and CSS's.
