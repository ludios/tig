# Nix packaging

- `flake.nix` and `nix/package.nix` (a port of nixpkgs' tig package) build tig with the syntax filter. The installCheckPhase starts the installed daemon and fails the build if it doesn't listen, so a language table or vendored grammar that fails to load breaks the build.
- A change to the production dependencies in `tools/tig-syntax-filter/pnpm-lock.yaml` (shiki, ayy, logtape) changes `pnpmDeps.hash` (fetcherVersion 4); a change to devDependencies doesn't. Blank the hash before rebuilding. With the old hash, nix reuses the old store path, and the failure shows up later as `ERR_PNPM_NO_OFFLINE_TARBALL` in the tig build.
- nixpkgs has its own copy at `~/code/system/nixpkgs/pkgs/by-name/ti/tig`; keep the two copies in sync. The installed tig gets a change only after that copy's pin (rev and hash) is bumped.
- To bump the nixpkgs copy to a new ludios/tig revision: `git fetch` over ssh fails on this machine, so use `git ls-remote https://github.com/ludios/tig`. The `nix hash path` of a `git archive REV` extraction equals fetchFromGitHub's hash.
- nixpkgs' `prime` can carry a staging squash that rebuilds the whole stdenv (about 500 derivations), even for `tig.src`. Run `nix-build -A tig` there only after a `--dry-run`. To verify a bump instead, make a temporary worktree at the last commit that touched tig, and build `pkgs.callPackage EDITED_PACKAGE_NIX {}`.
- The package wraps tig with `--prefix PATH $out/bin` so that tig finds `tig-syntax-filter`. Offered, not done: let tig look for a bare `tig-syntax-filter` next to its own binary (`src/apps.c`).
- A running daemon's environment names its store path, which keeps that path a GC root. Old daemons therefore survive garbage collection after upgrades.
