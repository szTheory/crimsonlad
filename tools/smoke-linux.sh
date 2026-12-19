#!/bin/sh
set -eu
export LC_ALL=C
[ "$#" -eq 1 ] || { echo 'usage: tools/smoke-linux.sh PATH_TO_ARCHIVE' >&2; exit 1; }
archive=$(realpath "$1")
cd "$(git rev-parse --show-toplevel)"
stage_start=$(date +%s)
stage_done() {
    now=$(date +%s)
    printf 'Stage %s: %ss\n' "$1" "$((now - stage_start))"
    stage_start=$now
}
scratch=$(mktemp -d "${TMPDIR:-/tmp}/crimsonlad-install.XXXXXX")
xvfb=
frontend=
cleanup() {
    status=$?
    [ "$status" -eq 0 ] || printf 'Smoke exit status %s\n' "$status" >&2
    if [ -n "$frontend" ]; then
        kill "$frontend" 2>/dev/null || true
        wait "$frontend" 2>/dev/null || true
    fi
    if [ -n "$xvfb" ]; then
        kill "$xvfb" 2>/dev/null || true
        wait "$xvfb" 2>/dev/null || true
    fi
    rm -rf -- "$scratch"
}
trap cleanup EXIT
trap 'echo "Smoke received HUP" >&2; exit 1' HUP
trap 'echo "Smoke received INT" >&2; exit 1' INT
trap 'echo "Smoke received TERM" >&2; exit 1' TERM
stage="$scratch/installed"
user="$scratch/user"
mkdir -p "$stage" "$scratch/runtime" "$user/config" "$user/data" "$user/cache" "$user/state" \
    "$user/saves" "$user/states" "$user/system" "$user/screenshots"
# The frontend must not read or write the caller's own directories.
export HOME="$user" XDG_CONFIG_HOME="$user/config" XDG_DATA_HOME="$user/data" \
    XDG_CACHE_HOME="$user/cache" XDG_STATE_HOME="$user/state"
chmod 700 "$scratch/runtime"
printf '%s\n' BUILD.txt CrimsonLad.cfg FILES.sha256 LIBRETRO-LICENSE.txt LICENSE \
    README.md crimsonlad-diagnostic.vb crimsonlad_libretro.info \
    crimsonlad_libretro.so es_systems.xml > "$scratch/expected"
tar -tzf "$archive" | sort > "$scratch/members"
cmp "$scratch/expected" "$scratch/members"
tar -xzf "$archive" -C "$stage"
(
    cd "$stage"
    sha256sum -c FILES.sha256
)
grep -Fx 'corename = "CrimsonLad"' "$stage/crimsonlad_libretro.info"
grep -Fx 'supported_extensions = "vb|vboy"' "$stage/crimsonlad_libretro.info"
grep -Fx 'systemid = "virtualboy"' "$stage/crimsonlad_libretro.info"
grep -Fx 'systemname = "Virtual Boy"' "$stage/crimsonlad_libretro.info"
grep -Fx 'savestate = "false"' "$stage/crimsonlad_libretro.info"
grep -Fx 'firmware_count = 0' "$stage/crimsonlad_libretro.info"
# The archive must carry the tracked files exactly.
cmp "$stage/es_systems.xml" esde/es_systems.xml
cmp "$stage/CrimsonLad.cfg" esde/CrimsonLad.cfg
# The profile's required clears, one by one: a removed clear would otherwise
# still match the tracked file.
for setting in \
    'input_pause_toggle_btn = "nul"' \
    'input_screenshot_btn = "nul"' \
    'input_exit_emulator_btn = "nul"' \
    'input_fps_toggle_btn = "nul"' \
    'input_menu_toggle_btn = "nul"' \
    'input_reset_btn = "nul"' \
    'input_rewind_axis = "nul"' \
    'input_runahead_toggle_btn = "nul"' \
    'input_toggle_fast_forward_axis = "nul"' \
    'input_enable_hotkey_btn = "nul"' \
    'input_quit_gamepad_combo = "4"' \
    'input_load_state_axis = "nul"' \
    'input_load_state_btn = "nul"' \
    'input_save_state_axis = "nul"' \
    'input_save_state_btn = "nul"' \
    'input_state_slot_decrease_axis = "nul"' \
    'input_state_slot_decrease_btn = "nul"' \
    'input_state_slot_increase_axis = "nul"' \
    'input_state_slot_increase_btn = "nul"' \
    'run_ahead_hide_warnings = "true"'
do
    grep -Fx "$setting" "$stage/CrimsonLad.cfg" || {
        echo "Profile is missing: $setting" >&2
        exit 1
    }
done
grep -Fx 'Platform: Linux x86-64' "$stage/BUILD.txt"
stage_done unpack

"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -Ifixtures -isystem third_party \
    fixtures/diagnostic.c fixtures/witness-cart.c tests/libretro.c "$stage/crimsonlad_libretro.so" \
    -o "$scratch/installed-probe"
stage_done probe-build
"$scratch/installed-probe" "$stage/crimsonlad-diagnostic.vb"
glibc=$(objdump -T "$stage/crimsonlad_libretro.so" | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -1)
[ -n "$glibc" ] || { echo 'No GLIBC symbol version found in the core' >&2; exit 1; }
printf 'Highest GLIBC symbol version: %s\n' "$glibc"
stage_done probe-run

echo 'Stage frontend-start'
Xvfb -displayfd 3 -screen 0 1024x768x24 -nolisten tcp 3>"$scratch/display" >"$scratch/xvfb.log" 2>&1 &
xvfb=$!
# A loaded runner can take several seconds to start the virtual display.
tries=0
while [ ! -s "$scratch/display" ] && [ "$tries" -lt 100 ]; do
    kill -0 "$xvfb" 2>/dev/null || {
        echo 'The virtual display exited before it was ready' >&2
        cat "$scratch/xvfb.log"
        exit 1
    }
    sleep 0.1
    tries=$((tries + 1))
done
[ -s "$scratch/display" ] || {
    echo 'The virtual display was not ready after 10 seconds' >&2
    cat "$scratch/xvfb.log"
    exit 1
}
DISPLAY=":$(cat "$scratch/display")"
export DISPLAY
export XDG_RUNTIME_DIR="$scratch/runtime"
export SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software
# SDL writes what the frontend plays to this file instead of a sound device.
export SDL_AUDIODRIVER=disk SDL_DISKAUDIOFILE="$scratch/audio.raw"
export SMOKE_AUDIO_CAPTURE="$SDL_DISKAUDIOFILE"

cat > "$scratch/retroarch.cfg" <<'CONFIG'
video_driver = "sdl2"
video_fullscreen = "false"
video_scale = "2.0"
video_smooth = "false"
video_vsync = "false"
video_force_aspect = "true"
input_driver = "sdl2"
input_player1_up = "up"
input_exit_emulator = "escape"
quit_press_twice = "false"
audio_enable = "true"
audio_driver = "sdl2"
audio_enable_menu = "false"
config_save_on_exit = "false"
auto_overrides_enable = "false"
auto_remaps_enable = "false"
video_font_enable = "false"
menu_show_start_screen = "false"
savefiles_in_content_dir = "false"
savestates_in_content_dir = "false"
savestate_auto_save = "false"
savestate_auto_load = "false"
CONFIG
printf '%s = "%s"\n' savefile_directory "$user/saves" savestate_directory "$user/states" \
    system_directory "$user/system" screenshot_directory "$user/screenshots" \
    >> "$scratch/retroarch.cfg"
# The launch comes from the shipped ES-DE command, not a copy of it, so a
# template that stops matching the argv fails here.
derive_launch() {
    sed -n 's|.*<command label="CrimsonLad">\(.*\)</command>.*|\1|p' "$1" |
        sed -e "s|%EMULATOR_RETROARCH%|retroarch --config $scratch/retroarch.cfg --verbose|g" \
            -e "s|%CORE_RETROARCH%|$stage|g" \
            -e "s|%ROM%|$stage/crimsonlad-diagnostic.vb|g"
}
launch=$(derive_launch "$stage/es_systems.xml")
[ -n "$launch" ] || { echo 'The ES-DE file has no CrimsonLad command' >&2; exit 1; }
# shellcheck disable=SC2086 # The command is a word list by design.
set -- $launch
timeout -k 2 30 "$@" > "$scratch/frontend.log" 2>&1 &
frontend=$!
if ! timeout 28 python3 tests/retroarch-display.py; then
    tail -60 "$scratch/frontend.log"
    xdotool search --onlyvisible --name . getwindowname %@ 2>/dev/null || true
    exit 1
fi
status=0
wait "$frontend" || status=$?
frontend=
if [ "$status" -ne 0 ]; then
    tail -60 "$scratch/frontend.log"
    echo "RetroArch did not exit cleanly: status $status" >&2
    exit "$status"
fi
stage_done frontend
# The derivation is live: a template that names another core must produce a
# different launch, and that launch must fail.
sed 's|crimsonlad_libretro.so|absent_libretro.so|' "$stage/es_systems.xml" >"$scratch/absent.xml"
mutated=$(derive_launch "$scratch/absent.xml")
[ -n "$mutated" ] && [ "$mutated" != "$launch" ] ||
    { echo 'The launch derivation ignored the shipped template' >&2; exit 1; }
# shellcheck disable=SC2086 # The command is a word list by design.
set -- $mutated
timeout -k 2 15 "$@" >"$scratch/absent.log" 2>&1 || true
if ! grep -qi 'fatal error\|failed to load' "$scratch/absent.log"; then
    tail -20 "$scratch/absent.log"
    echo 'A launch naming a missing core did not report a load failure' >&2
    exit 1
fi
printf '%s\n' 'ES-DE launch template and missing-core control passed'
(cd "$stage" && find . -mindepth 1 | sed 's|^\./||' | sort) > "$scratch/after"
cmp "$scratch/expected" "$scratch/after" ||
    { echo 'The frontend changed the extracted package directory' >&2; exit 1; }
(cd "$stage" && sha256sum --quiet -c FILES.sha256)
if ! grep -Fq "Redirecting save file to \"$user/saves/" "$scratch/frontend.log" ||
    ! grep -Fq "Redirecting save state to \"$user/states/" "$scratch/frontend.log"; then
    grep -i 'redirecting' "$scratch/frontend.log" || true
    echo 'The frontend save and state paths are not inside the scratch directory' >&2
    exit 1
fi
printf 'Installed frontend: %s\n' "$(retroarch --version | sed -n '2p')"
printf 'Installed test platform: %s\n' "$(uname -sm)"
printf 'Display probe runtime: %s\n' "$(python3 --version)"
sed -n '1,3p' "$stage/BUILD.txt"
sha256sum "$archive" | awk '{print "Verified archive SHA-256: " $1}'
