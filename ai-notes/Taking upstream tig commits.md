# Taking upstream tig commits

Upstream is the `origin` remote (jonas/tig); `gh` is the fork (ludios/tig). On 2026-11-14 the user chose `git cherry-pick -x` over merging origin/master. Find new upstream work with `git cherry -v prime origin/master`, which compares patch ids, not with `git log prime..origin/master`.

Keep each pick's upstream authorship and message, and don't restyle the code (e.g. by adding braces), so that later picks apply cleanly.

Expected `+` lines in `git cherry`'s output (decided on 2026-11-14):

- 7df68c1b5df1 (tab sizes greater than 8): `prime` already had the fix (631e1a396449); only its test was taken (c0c1685db640).
- 32b66234f243 (index changes in a file-filtered main view, #1451): taken as ead1340f113b, then reverted in 63543f0af34e. It caused a busy refresh loop in subdirectories, because the main view resolved file arguments from the working directory and the status view from the repository's root. It also made tig exit mid-session with "No revisions match", and it anchored the graph wrongly with `--all` or `--reverse`. To take it again, first make every view resolve file arguments the same way. For the anchor, the chosen design was rows at the top without graph edges.

Changes on the fork, on top of the picks, where later upstream versions of the same code may conflict:

- the order of `--not` in `filter_options` (725c9d531c5c);
- arguments that the stash view doesn't pass on (c34e6e0ebf8d);
- `argv_appendn()` folded into `argv_append()` (444976481dd1); upstream's diff.c still calls `argv_appendn()`.
