#!/bin/sh
# Tests files/usr/sbin/meshd-prepare in a directory of its own.
# Usage: test_prepare.sh <meshd-prepare> <empty directory> [shell]
mkdir -p "$2/bin" || exit 1
script=$1 root=$(cd "$2" && pwd) shell=${3:-sh}
failed=0 count=0
D=$root/etc/wireless/mediatek

# A uci that knows only the repeater section.
cat > "$root/bin/uci" <<'EOF'
#!/bin/sh
case "$3" in
	wireless.repeater.mode) [ -n "$FAKE_REPEATER" ] && echo sta ;;
	wireless.repeater.disabled) [ "$FAKE_REPEATER" = off ] && echo 1 ;;
esac
EOF
chmod +x "$root/bin/uci"
# Notes the modes, because not every file system has them.
real_chmod=$(command -v chmod)
printf '#!/bin/sh\necho "$@" >> "%s/modes"\nexec "%s" "$@"\n' "$root" "$real_chmod" > "$root/bin/chmod"
chmod +x "$root/bin/chmod"
modes() { grep -c -F -- "$1" "$root/modes" 2>/dev/null; }
if ! command -v flock >/dev/null 2>&1; then printf '#!/bin/sh\nexit 0\n' > "$root/bin/flock"; chmod +x "$root/bin/flock"; fi

fresh() {
	rm -rf "${root:?}/etc" "${root:?}/var"
	mkdir -p "$D"
	printf '#The word of "Default" must not be removed\nDefault\nA=1\nMapEnable=0\nMapMode=%s\nZ=$x \\ "y"\n' "$1" > "$D/mt7981.dbdc.b0.dat"
	printf '#The word of "Default" must not be removed\nDefault\nB=2\nMapMode=%s\n' "${2-$1}" > "$D/mt7981.dbdc.b1.dat"
}
run() { out=$(PATH="$root/bin:$PATH" MESHD_ROOT="$root" "$shell" "$script" "$@" 2>&1); rc=$?; }
expect() {
	count=$((count + 1))
	if [ "$2" != "$3" ]; then echo "FAILED: $1: expected '$2', got '$3' ($out)"; failed=$((failed + 1)); fi
}
state() { printf %s "$out" | sed 's/.*"state":"\([^"]*\)".*/\1/'; }
mode() { sed -n 's/^MapMode=//p' "$D/mt7981.dbdc.$1.dat"; }
left() { ls -A "$D" | wc -l | tr -d ' '; }

fresh 0; run snapshot; run check
expect 'off' off "$(state)"; expect 'off status' 1 $rc
cp "$D/mt7981.dbdc.b0.dat" "$root/before"
run enable
expect 'enable' restart-needed "$(state)"; expect 'enable status' 2 $rc
expect 'first profile' 3 "$(mode b0)"; expect 'second profile' 3 "$(mode b1)"; expect 'no temporary files' 2 "$(left)"
sed 's/^MapMode=0$/MapMode=3/' "$root/before" > "$root/wanted"
cmp -s "$root/wanted" "$D/mt7981.dbdc.b0.dat"; expect 'only one line changed' 0 $?
cmp -s "$root/before" "$root/etc/meshd/profiles/mt7981.dbdc.b0.dat.orig"; expect 'copy of the original' 0 $?
run enable; expect 'enable again' 2 $rc
cmp -s "$root/before" "$root/etc/meshd/profiles/mt7981.dbdc.b0.dat.orig"; expect 'copy is kept' 0 $?
rm "$root/var/run/meshd.mapmode"; run snapshot; run check
expect 'after the restart' ready "$(state)"; expect 'ready status' 0 $rc
run disable; expect 'disable' 2 $rc; expect 'disabled' 0 "$(mode b0)"
run enable; expect 'back without a restart' 0 $rc

# The copies contain Wi-Fi keys. Those of older versions are put right at the next start.
# Where modes exist they are read. Elsewhere the calls count, which a busybox sh may
# not make: it has a chmod of its own.
touch "$root/x"; "$real_chmod" 600 "$root/x"
has_modes=; [ "$(stat -c %a "$root/x" 2>/dev/null)" = 600 ] && has_modes=1
fresh 0; : > "$root/modes"; run enable
[ -n "$has_modes" ] || expect 'private directories' 1 "$(modes "700 $root/etc/meshd $root/etc/meshd/profiles")"
old=$root/etc/meshd/profiles/mt7981.dbdc.b0.dat.orig
"$real_chmod" 644 "$old"; : > "$root/modes"; run snapshot
[ -n "$has_modes" ] || expect 'private copy' 1 "$(modes "600 $old")"
if [ -n "$has_modes" ]; then
	expect 'mode of the copy' 600 "$(stat -c %a "$old")"; expect 'mode of the directory' 700 "$(stat -c %a "${old%/*}")"
	rm -r "$root/etc/meshd"; run disable; run enable; expect 'mode of a new copy' 600 "$(stat -c %a "$old")"
fi

fresh 0; run enable; expect 'enable without a snapshot' 2 $rc
fresh 0; run disable; expect 'disable when off' 0 $rc; expect 'nothing saved' 1 "$([ -e "$root/etc/meshd" ]; echo $?)"
fresh 0; FAKE_REPEATER=on; export FAKE_REPEATER; run enable
expect 'repeater active' refused "$(state)"; expect 'repeater status' 3 $rc; expect 'unchanged' 0 "$(mode b0)"
run disable; expect 'disable with repeater' 0 $rc
FAKE_REPEATER=off; run enable; expect 'repeater switched off' 2 $rc
FAKE_REPEATER=

fresh 3 0; run check; expect 'mixed' incomplete "$(state)"
run enable; expect 'mixed is repaired' 3 "$(mode b1)"
for bad in 1 2 '3 ' ''; do
	fresh "$bad" 0; run enable; expect "mode '$bad' refused" 3 $rc; expect 'other file unchanged' 0 "$(mode b1)"
done
fresh 0; echo 'MapMode=0' >> "$D/mt7981.dbdc.b1.dat"; run enable; expect 'two lines' 3 $rc; expect 'unchanged' 0 "$(mode b0)"
fresh 0; rm "$D/mt7981.dbdc.b1.dat"; run enable; expect 'missing file' 3 $rc; expect 'unchanged' 0 "$(mode b0)"
# The grep of MSYS ignores carriage returns.
if ! printf 'a\r\n' | grep -q 'a$'; then
	fresh 0; sed 's/$/\r/' "$D/mt7981.dbdc.b0.dat" > "$root/crlf"; cp "$root/crlf" "$D/mt7981.dbdc.b0.dat"; run enable; expect 'CRLF' 3 $rc
fi
fresh 0; sed '/^Default$/d' "$D/mt7981.dbdc.b0.dat" > "$root/x"; cp "$root/x" "$D/mt7981.dbdc.b0.dat"; run enable; expect 'no Default' 3 $rc
# The same on an MT7986, whose profiles have other names.
fresh 0; for b in b0 b1; do mv "$D/mt7981.dbdc.$b.dat" "$D/mt7986-ax6000.dbdc.$b.dat"; done
run snapshot; run enable; expect 'MT7986' restart-needed "$(state)"
expect 'MT7986 profiles' 2 "$(cat "$D"/mt7986-ax6000.dbdc.b?.dat | grep -c '^MapMode=3$')"; expect 'MT7986 copies' 2 "$(find "$root/etc/meshd/profiles" -name 'mt7986*orig' | wc -l)"
run nonsense; expect 'usage' 3 $rc

echo "$count checks, $failed failed"
[ $failed = 0 ]
