#!/bin/sh
# Runs test binaries JOBS at a time (`make test`; TEST_JOBS=1 for one at a
# time). Each one's output goes to build/test-out/NAME.out; a line per suite
# (its last: "N passed, M failed", its seconds), a failed suite's whole
# output, then the totals. Exits 1 when any suite failed or crashed.
# Taken from a sibling project's. The suites run from tests/
# (their data/ is relative).
#
#   tools/run_tests.sh JOBS BINARY...
#
# TEST_WRAP, when set, goes before each binary (`make TSAN=1`: stdbuf -oL,
# since TSan's _exit() flushes stdio -- a forked child's exit would write
# its parent's buffered lines a second time, after the totals)
jobs=$1
shift
# no wine prefix found by default (ctui-daw's own, ~/.cache/ctui-daw/
# winhost): the suites' plugins are theirs (make test-wine sets one)
export CTUI_DAW_WINE="${CTUI_DAW_WINE-off}"
out=${TEST_OUT:-build/test-out}
rm -rf "$out"
mkdir -p "$out"
# the suites log into ./ctui.log (ctui's logger, the cwd's), all of them
# into one, and nothing else clears it: one run's worth kept (it had
# grown past 500 MB); none reads an earlier run's
: > tests/ctui.log
for t in "$@"; do echo "$t"; done |
	xargs -P"$jobs" -I{} sh -c \
		'n=$(basename {}); s=$(date +%s%N); (cd tests && $TEST_WRAP ../{}) > '"$out"'/$n.out 2>&1
		echo $? $((($(date +%s%N) - s) / 1000000)) > '"$out"'/$n.rc'
pass=0 fail=0 bad=
for t in "$@"; do
	n=$(basename "$t")
	read -r rc ms < "$out/$n.rc" 2>/dev/null || rc="?" ms=0
	# daw_test.h's last line: "N passed, M failed"
	last=$(tail -n 1 "$out/$n.out" | tr -d '\r') # wine's lines end in CR LF
	last=${last#-- }
	last=${last% --}
	case $last in
	*" passed, "*" failed")
		pass=$((pass + ${last%% passed*}))
		f=${last#* passed, }
		fail=$((fail + ${f%% failed*}))
		;;
	esac
	if [ "$rc" = 0 ]; then
		printf '%-24s %-22s %3d.%01d s\n' "${n#test-}" "$last" \
			$((ms / 1000)) $((ms % 1000 / 100))
	else
		bad="$bad ${n#test-}"
		printf -- '-- %s: exit %s --\n' "$n" "$rc"
		cat "$out/$n.out"
	fi
done
# a run that logged nothing leaves no empty file behind
[ -s tests/ctui.log ] || rm -f tests/ctui.log
echo "$# suites, $pass passed, $fail failed${bad:+; failed:$bad} (outputs in $out/)"
[ -z "$bad" ]
