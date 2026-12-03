# Language detection decisions

`detect_lang()` in `tools/tig-syntax-filter/src/lang_map.ts` follows VS Code (`languagesAssociations.ts` and `languagesRegistry.ts` in `~/cloned/vscode`), quirks included, except where this note says otherwise. On 2026-11-26 a report called several behaviours regressions; each one was VS Code's own behaviour.

Kept as in VS Code:

- The loose shell first-line pattern (`\bsh` and so on, without a trailing word boundary). In ~/code it colours 21 scripts without an extension correctly (13 bash nix-shell scripts and 8 `#! @shell@` nixpkgs templates) and 12 wrongly. Matching the whole interpreter would uncolour all 33.
- A filename pattern beats an extension, so `Dockerfile.patch` is docker. A rule that let an extension beat a trailing `*` would also make `Dockerfile.erb` ERB.
- `*.log.?` as a literal suffix, `.t` as Perl, `.txt` as plain text, and `.mk` as make.

Changed:

- `.nu` is nushell, by its extension only (9 files). Be wary of adding `^#!.*\bX\b` first-line patterns to `extra_langs`: they are tried before VS Code's, so `\bnu\b` would claim `#!/home/nu/venv/bin/python`.
- `dockerfile*.dockerignore` and `containerfile*.dockerignore` are ini, through longer patterns (2 files).
- `first_line_regex()` anchors every alternative (`^(?:...)`), while VS Code anchors only the first. Raku's shebang therefore lives in `extra_langs`. No real file changed.
- `shebang_program()` (`src/shebang.ts`) matches the shebangs in `extra_langs`. The user chose this tokenizer over a wider regex. It walks env's words as getopt would (short and long options, operands, `--`, `-`, assignments, `-S`, quotes), and busybox's too. The regex it replaced backtracked exponentially (20 copies of `-u=x` took 115 ms), so never put overlapping alternatives inside `(...)*` in a first-line pattern. Only one real file changed: the kernel's `check-sysctl-docs`, now awk.

Declined:

- Parsing nix-shell's `-i`: it would fix 2 files.
- An indented `<svg` or `my class` on the first line. VS Code matches these unanchored, and allowing `^\s*` would also accept `  #!/bin/sh`.
- `Jenkinsfile*.containerignore` as groovy. `*.dockerignore` (14 characters) loses to VS Code's `containerfile.*` (15), so a general fix needs a Containerfile glob, and no real file has such a name.

## Surveying ~/code for a rule change

Data beat intuition here: the report claimed that nix-shell scripts were mostly Python, which was wrong for this nixpkgs checkout.

1. Find the repositories with `find ~/code -maxdepth 4 -name .git`.
2. Dump each repository's `git ls-files` to a JSONL file once, with the first line of every file that no path rule decides or that a pattern matched (about 35 s for 1.1M files).
3. Copy the old `lang_map.ts` and `vscode_langs.ts` aside.
4. Diff the old and the new `detect_lang()` over the JSONL file.
