# Upgrading Blood

Pre-alpha; no back-compat before 1.0. Order: compiler, notes, lockfile, rewrites, checks.

## 1. Compiler and pin

```sh
blood update --check # 0 current/no rollout, 1 available, 2 error
blood update # installs + sets default (POSIX)
blood toolchain use X.Y.Z # pin manifest (pass --from in step 4)
```

- `blood update`: `--check`, `--offline` (plus `--json`; `--offline`/`BLOOD_OFFLINE=1` exits 2). `--check` exits 0 when newer, paused, or outside rollout. POSIX updates `~/.blood/toolchains/` only, prints `UPGRADE.md` if present, keeps `toolchain:`. Windows prints `install.ps1` steps.
- `blood toolchain`: `install|default|use <X.Y.Z>` (no `v`), `list`. Windows lacks `install`, auto-download, `default`. Env vars: `blood guide packages`.

## 2. Notes, API diff, and skill

Archives (and release assets) ship migrations and skill:

| Platform | Default root | Migrations | Skill |
|---|---|---|---|
| POSIX | `~/.blood/toolchains/v<X.Y.Z>/` | `share/migrations/` | `share/skill/` |
| Windows | `%LOCALAPPDATA%\Programs\Blood\` | `share/blood/migrations/` | `share/blood/skill/` |

Migrations hold `UPGRADE.md`, `api-diff.txt`, `to-*.blood`; read notes first and refresh local skill copies. POSIX refuses group/world-writable (`0775`) manual extracts: run `chmod -R go-w <dir>`.

## 3. Packages

```sh
blood pkg update [NAME] # package.lock only
blood pkg fetch # fetch/verify package.lock
```

- `source: .Blood` locks to `refs/tags/v<X.Y.Z>` (no `@ref`/`--tag`/`--branch`/`--rev`). Run `blood pkg update` (`--dry-run`, `--offline`; no `--frozen`) before `rewrite --to` (stale lock refs fail preview too); on older pins, prefix `BLOOD_TOOLCHAIN=local` (or `X.Y.Z`).
- `blood pkg fetch` (`--offline`) keeps `package.lock`; `--frozen` checks cache offline.

## 4. `blood rewrite`

```sh
blood rewrite --list # built-in passes (--json ok)
blood rewrite --to X.Y.Z [--from A.B.C] [--apply] # cumulative (from, to]
blood rewrite --pass NAME [--apply] [--in DIR]... # preview
blood rewrite RULES.blood [--from A.B.C] [--apply] # Migration file
```

- `--to`/`--pass`/`RULES.blood`: POSIX live fs (Windows exits 2); repeatable rel `--in DIR`; `--json` ok. `--list` rejects other flags.
- `--to` composes all bundled `to-*.blood` in `(from, to]`, stops at a `bridge`, and bumps root-manifest `toolchain:` unless `--in`. It reads only `toolchain:`: pass `--from` if unpinned or pre-bumped (also `RULES.blood` with `from_before`). For trusted pins below `0.0.30`, prefix `BLOOD_TOOLCHAIN=local`.
- Syntax-only `--pass`/`RULES.blood` commit per file; planned runs (`leading-dot`, manifest passes) and `--to` commit as one batch.
- `--apply` needs a clean Git tree (incl. `package.lock`, untracked; commit it or pass `--allow-dirty`; 1 untracked `RULES.blood` ok).

Idempotent passes:

| Pass | Rewrites |
|---|---|
| `namespace-semicolon` | Strips trailing `;` on `namespace` |
| `explicit-visibility` | Adds `pub` to bare top-level items (not `test`/`impl`) and bare struct fields |
| `bare-match-variant` | Drops empty `{}`/`{ .. }` on `.V` in `match`, `is`, `let ... else` |
| `leading-dot` | `E.V` to `.V` where type-check stays clean (batch) |
| `callable-type` | Pipe closure types to `A -> R`; drops extra 1-param parens |
| `attribute-syntax` | `=`-keyed attr args to `:`; drops empty `@attr()` parens |
| `drop-batches` | Drops default-equivalent `batches:` in `package.blood` (else refuses; batch) |
| `ffi-links` | `Ffi` OS keys to `links` (batch) |

`strip-priv` is disabled (reserved, idempotent; not in `--list`, exits 2).

`Migration` (`schema_version: 1`; opt `to`, `bridge`, `.Pass.from_before`, `origin`: `.Std`/`.Blood`/`.Workspace`/`.Git`):

```text
Migration { rules: [
  .Rename { from: "cache.Old", to: "cache.New", origin: .Blood }
  .Replace { pattern: r#"cache.old($x)"#, to: r#"cache.new($x)"# }
  .Note { symbol: "cache.gone", message: "use cache.New", origin: .Blood }
  .Pass { name: "namespace-semicolon" }
] }
```

- Order: manifest `.Pass` (`drop-batches`, `ffi-links`), `.Rename`/`.Note`, `.Replace` (typed, exact live `pub` paths; before bumping), `leading-dot`, syntax `.Pass`. `--to` overlays removed externals for `.Rename`/`.Note` only, isolates `.Replace`, holds pin if deferred, skipped, or unbound (`std`, present pkg, bare).
- `.Rename` re-stages (blocked: exit 1); skips `x.method()` (blocks unpaired local moves; notes external/merge; paired ok).

## 5. `blood lint --fix` and verify

```sh
blood lint --fix --dry-run # preview (needs --fix)
blood lint --fix # writes after overlay re-check
```

- Writes directly (no clean-tree check); aborts on overlay error. `--frozen` needs `--dry-run`.
- Autofixable (4): `redundant_self_copy`, `needless_clone` (not read-borrow advice), `dead_provide_arena`, `needless_get_cloned` (not `unmarked_copy`).
- Finish: `blood test`, `blood check`, `blood lint`; `blood build` for binaries.
