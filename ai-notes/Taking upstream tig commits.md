# Taking upstream tig commits

In this checkout, `origin` is upstream (https://github.com/jonas/tig) and `gh` is the fork (ludios/tig); in another clone, check `git remote -v` and fetch upstream first. On 2026-11-14 the user chose `git cherry-pick -x` over merging origin/master. Find new upstream work with `git cherry -v prime origin/master`, which compares patch ids, not with `git log prime..origin/master`.

Keep each pick's upstream authorship and message, and don't restyle the code (e.g. by adding braces), so that later picks apply cleanly.

Pick in a `git clone --shared`, build and test there, then `git fetch` the clone's branch and `git merge --ff-only` it here. On 2027-01-01 that took everything up to fb7835fed71f, as 8402b05e3884 to c63b83021db3.

Upstream commits that `git cherry` misreports:

- 7df68c1b5df1 (tab sizes greater than 8) shows as `+`, but `prime` already had the fix (631e1a396449); only its test was taken (c0c1685db640).
- 8ace0f7e591b (diff line numbers, #1463) shows as `+`, but it was taken as b240dd56b874, which differs because the fork's loops also skip wrapped rows.
- 32b66234f243 (index changes in a file-filtered main view, #1451) shows as `-`, because it was taken as ead1340f113b, but bca1296f1a8c reverted it. Before taking it again, read the revert's message, which lists what went wrong: among other things, the main view resolved file arguments from the working directory and the status view from the repository's root, and only the main view's index check was filtered. For the graph anchor, the chosen design was rows at the top without graph edges.

Changes on the fork, on top of the picks, where later upstream versions of the same code may conflict:

- the order of `--not` in `filter_options` (4c68cbf8d806);
- arguments that the stash view doesn't pass on (e7517d496d4e);
- `status_update_files()` leaves nested repositories alone and goes on after a failure (060e8262822d), and its `git add` takes literal pathspecs (388b4ad7bbdd); both fix bugs in upstream's e8aefd91bd1c (#1464);
- `parse_chunk_header()` reads the first parent's range of a combined diff (c2b9d6b9769b), which upstream's 8ace0f7e591b (#1463) needs for the line numbers it counts;
- `argv_appendn()` folded into `argv_append()` (e5071de4bedc); upstream's diff.c still calls `argv_appendn()`.
