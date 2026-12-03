#!/usr/bin/env bash
# Install/uninstall a built mod into the game's binary folder.
#
#   meta/tools/deploy.sh install   [--game rememberme] [--preset mingw-i686-release]
#   meta/tools/deploy.sh uninstall [--game rememberme]
#   meta/tools/deploy.sh status    [--game rememberme]
#
# Installed files are recorded in <bin dir>/.vrmod-installed. The script never
# overwrites a file it didn't install, and uninstall only removes recorded files.
#
# Hot-reload builds (--preset mingw-i686-hotreload) also install the module
# (<ModName>.dll); a running game picks up a changed one by itself. Files are
# replaced by rename, never rewritten in place, and unchanged ones are skipped.
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
action="${1:-}"; shift || true
game="rememberme"
preset="mingw-i686-release"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --game)   game="$2"; shift 2 ;;
    --preset) preset="$2"; shift 2 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done

env_file="$repo/src/games/$game/deploy.env"
[[ -f "$env_file" ]] || { echo "no $env_file" >&2; exit 1; }
# shellcheck source=/dev/null
source "$env_file"

bin_dir="$repo/$GAME_BIN_DIR"
build_dir="$repo/build/$preset/games/$game"
manifest="$bin_dir/.vrmod-installed"
[[ -d "$bin_dir" ]] || { echo "game folder not found: $bin_dir" >&2; exit 1; }

recorded() { [[ -f "$manifest" ]] && grep -qxF "$1" "$manifest"; }

# MOD_FILES plus any other DLL in the build (a hot-reload build's module).
files="$MOD_FILES"
if [[ -d "$build_dir" ]]; then
  for path in "$build_dir"/*.dll; do
    [[ -e "$path" ]] || continue
    f="$(basename "$path")"
    [[ " $files " == *" $f "* ]] || files="$files $f"
  done
fi

case "$action" in
  install)
    for f in $files; do
      [[ -f "$build_dir/$f" ]] || { echo "missing build output: $build_dir/$f (build first)" >&2; exit 1; }
      if [[ -e "$bin_dir/$f" ]] && ! recorded "$f"; then
        echo "refusing to overwrite $bin_dir/$f: not installed by this script" >&2; exit 1
      fi
    done
    for f in $files; do
      # Keep the user's edited config; only install the default if absent.
      if [[ "$f" == *.ini && -e "$bin_dir/$f" ]]; then
        echo "kept existing $f"
      elif cmp -s "$build_dir/$f" "$bin_dir/$f"; then
        echo "unchanged $f"
      else
        # Copy, then rename over: a running game keeps its mapped copy intact,
        # and the hot-reload loader never sees a half-written module.
        cp "$build_dir/$f" "$bin_dir/.$f.tmp"
        mv -f "$bin_dir/.$f.tmp" "$bin_dir/$f"
        echo "installed $f"
      fi
      recorded "$f" || echo "$f" >> "$manifest"
    done
    echo
    echo "Steam launch options (app $STEAM_APP_ID) need the DLL override, e.g.:"
    echo "  WINEDLLOVERRIDES=\"dinput8=n,b\" %command%"
    ;;
  uninstall)
    [[ -f "$manifest" ]] || { echo "nothing installed"; exit 0; }
    while IFS= read -r f; do
      [[ -n "$f" ]] || continue
      rm -f "$bin_dir/$f" && echo "removed $f"
      # The hot-reload loader's shadow copies.
      if [[ "$f" == *.dll && -d "$bin_dir/${f%.dll}.hot" ]]; then
        rm -rf "$bin_dir/${f%.dll}.hot" && echo "removed ${f%.dll}.hot/"
      fi
    done < "$manifest"
    rm -f "$manifest"
    ;;
  status)
    if [[ -f "$manifest" ]]; then
      echo "installed in $bin_dir:"; sed 's/^/  /' "$manifest"
    else
      echo "not installed"
    fi
    [[ -n "${LOG_FILE:-}" && -f "$bin_dir/$LOG_FILE" ]] && { echo; echo "last log lines:"; tail -n 15 "$bin_dir/$LOG_FILE"; }
    ;;
  *)
    sed -n '2,10p' "$0"; exit 2 ;;
esac
