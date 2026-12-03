# Vendored grammars

`tools/tig-syntax-filter/grammars/` and `src/vendored_langs.ts` add grammars that shiki doesn't bundle. A new vendored file must also be listed in DAEMON_INPUTS in `client/Makefile` and copied in `nix/package.nix`. `init_highlighter()` calls `read_vendored_langs()`, so a missing file stops the daemon at startup; nix's installCheckPhase catches that, and daemon.log records it.

## Template Toolkit (`.tt`)

On 2026-11-28 the user chose to vendor a grammar instead of mapping `.tt` to `html-derivative`, so that the `[% %]` in Hydra's templates (`~/code/system/hydra/subprojects/hydra/root`) get coloured.

- The source is samosad/vscode-template-toolkit (MIT; it registers `.tt`, `.tt3` and `.html.tt`) at 69e0de43ddc9; provenance is in `grammars/template-toolkit.LICENSE`. Its plists are byte-identical to Andy Wardley's Textmate-TT-0.02.tar.gz from template-toolkit.org, which has no license file (the site's footer says GPL or Perl Artistic). It isn't textmate/perl-template-toolkit.tmbundle, which is a different grammar, in one file, with scope `text.html.tt`. abw/vscode-tt2-syntax was rejected: it has no license, and its manifest's `".tt .ttml"` is one string.
- VS Code gives language `tt` the grammar registered last (`TMGrammarFactory.ts`). That is HTML+TT2 (`text.html.tt2`), which includes `source.tt2`, `source.css` and `source.js`, and a dangling but harmless `source.tt`.
- shiki's fork of vscode-textmate can't parse plists, so they were converted once to `grammars/*.tmLanguage.json` with Python's plistlib.
- A deliberate difference from VS Code: with `template: true` in `extra_langs`, a `.tt` file whose first line starts with `#!` is detected by that line (Hydra's `reproduce.tt` is a bash template). Of the 51 `.tt` files in ~/code and ~/cloned, 50 are Template Toolkit (4 of them are Firefox tooltool JSON manifests) and 1 is shell. There are neither Rails `.rb.tt` nor T4 files here, so reviewers' concerns about those were declined.
- Declined: upstream grammar bugs that VS Code shares, with almost no hits in Hydra. These are ignored `swallow` escapes, the ungrouped keyword alternations `\bGET|SET…\b`, a compact `%]` eaten by INCLUDE or BLOCK arguments, an unquoted `id=` leaking into HTML, `<script-x>`, RAWPERL, quirks of the old HTML grammar, and TT inside `<script>` coloured as JavaScript (9 Hydra files). Patching these would need grammar edits at load time, like `TOKEN_COLOR_OVERRIDES` for the theme. `.tt2` stays unmapped, because the extension doesn't register it.
- Cost: warm tokenization takes 5–28 ms per Hydra file. The first use takes 0.3–0.45 s, mostly to compile the regexes, including JavaScript's and CSS's.
