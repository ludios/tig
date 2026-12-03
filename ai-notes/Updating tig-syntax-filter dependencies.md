# Updating tig-syntax-filter dependencies

The last full update was on 2026-11-14 (to shiki 4.6.0, vitest 5.1.0 and others).

- Checks, in `tools/tig-syntax-filter`: `pnpm lint` (oxlint; silent on success), `pnpm check`, `pnpm test`.
- Other sessions edit `package.json` and `pnpm-lock.yaml` in this checkout too. Update in a `git clone --shared`, and wait for their uncommitted lockfile edits to land before you apply your patch.
- A change to the production dependencies changes the nix hash; see "Nix packaging.md".
- **A shiki update can change grammars.** Compare the output of the packaged filters of the two `nix build` results, each with its own `TIG_SYNTAX_SOCKET` and XDG directories (stop the daemons with `doc/slop/benchmarks/kill-sock-daemon.sh`). To see which grammars changed, diff `@shikijs/langs/dist/*.mjs` between the versions; often, the grammars of the languages in this repository's own diffs didn't change.
- For fidelity, compare against the grammar on VS Code's main branch (`gh api repos/microsoft/vscode/contents/extensions/LANG/syntaxes/...`), not against `~/cloned/vscode`, which is a snapshot from 2026-08-07 with stale grammar pins; write down the VS Code commit that you compared against. For shiki 4.6.0, tokenizing VS Code's own CSS files with the theme gave a clear verdict: all 71,660 lines matched VS Code main, while shiki 4.4.2 differed on 691.
- After a shiki update, regenerate `src/vscode_langs.ts` with `node scripts/gen-vscode-langs.ts VSCODE_CHECKOUT`, run in `tools/tig-syntax-filter` (it writes the file), because language ids or scopes can move. `test/lang_map.test.ts` fails if the table names a language that shiki lost. The generator maps VS Code's languages to shiki's by grammar scope name, embeds VS Code's LICENSE.txt in the table's header, and stops unless that file's first line is `MIT License`. Check a change to the table with the survey in "Language detection decisions.md".
