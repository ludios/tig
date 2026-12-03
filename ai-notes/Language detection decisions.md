# Language detection decisions

`detect_lang()` in `tools/tig-syntax-filter/src/lang_map.ts` follows VS Code (`languagesAssociations.ts` and `languagesRegistry.ts` in `~/cloned/vscode`), quirks included. The comments on `extra_langs` mark every deliberate difference; this note records the decisions of late November 2026 and their reasons. On 2026-11-26 a report called several behaviours regressions; each one was VS Code's own behaviour.

Kept as in VS Code:

- The loose shell first-line pattern (`\bsh` and so on, without a trailing word boundary). In ~/code it colours 21 scripts without an extension correctly (13 bash nix-shell scripts and 8 `#! @shell@` nixpkgs templates) and 12 wrongly. Matching the whole interpreter would uncolour all 33.
- A filename pattern beats an extension, so `Dockerfile.patch` is docker. A rule that let an extension beat a trailing `*` would also make `Dockerfile.erb` ERB.
- `*.log.?` as a literal suffix, `.t` as Perl, `.txt` as plain text, and `.mk` as make.

Changed:

- Nushell is detected by the `.nu` extension (9 files) and by an interpreter named `nu` in a shebang line (through `interpreter: /nu/`, which `shebang_program()` checks). For a shebang, use `interpreter`, not a `^#!.*\bX\b` first-line pattern: first-line patterns in `extra_langs` are tried before VS Code's, so `\bnu\b` would claim `#!/home/nu/venv/bin/python`.
- Docker's and Podman's ignore files for a particular Dockerfile or Containerfile (`dockerfile*.dockerignore`, `containerfile*.containerignore` and the two mixed forms) are ini, through patterns that are longer than VS Code's.
- `first_line_regex()` anchors every alternative (`^(?:...)`), while VS Code anchors only the first. Raku's shebang therefore lives in `extra_langs`. The survey didn't find a file that changed language.
- The `interpreter` of an `extra_langs` entry is matched against the program that `shebang_program()` (`src/shebang.ts`) finds in a shebang line. The user chose this tokenizer over a wider regex. It walks env's words roughly as env would (short and long options, operands, `--`, `-`, assignments, `-S`, quotes), and it takes the program after `busybox` as busybox would. The regex that it replaced backtracked exponentially (20 copies of `-u=x` took 115 ms), so never put overlapping alternatives inside `(...)*` in a first-line pattern. Matching interpreters (f5f22e2b1577) changed one real file, the kernel's `check-sysctl-docs`, to awk; the tokenizer (3dfd41a9e1d8) didn't change any.

Declined:

- Parsing nix-shell's `-i`: it would fix 2 files.
- Allowing indentation before a first-line `<svg` or `my class`. VS Code matches these unanchored, but allowing `^\s*` would also accept `  #!/bin/sh`.
- Making `Jenkinsfile*.containerignore` ini. VS Code's pattern `jenkinsfile*` makes it groovy, and tig keeps that; the survey didn't find a file with such a name.

## Surveying ~/code for a rule change

Data beat intuition here: the report claimed that nix-shell scripts were mostly Python, which was wrong for this nixpkgs checkout.

1. Find the repositories with `find ~/code -maxdepth 4 -name .git`.
2. Once, dump each repository's `git ls-files -z`, with the first line of every file, to a JSONL file.
3. Run the old and the new `detect_lang()` over the JSONL file, each from a `git worktree` of its own commit (copying only `lang_map.ts` aside would make both use the new `shebang.ts` and `lang_association.ts`), and diff the results.
