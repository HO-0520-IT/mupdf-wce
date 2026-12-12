#!/bin/sh
# gen-opj-config.sh -- generate openjpeg's opj_config_private.h the same way
# CMake's configure_file() does, but without requiring CMake.
#
# usage: ./gen-opj-config.sh [output-file]
#        ./gen-opj-config.sh --check      verify the committed file is current
#
# Inputs (next to this script):
#   opj_config_private.h.in   copy of upstream's opj_config_private.h.cmake.in
#   cegcc.vars                variable values for the cegcc/WinCE target
#
# The generated header is committed as opj_config_private.h so that
# build-ce.sh (and the standalone Linux verifier) compile exactly the same
# configuration without running CMake.
set -eu

DIR=$(cd "$(dirname "$0")" && pwd)
IN="$DIR/opj_config_private.h.in"
VARS="$DIR/cegcc.vars"
OUT="$DIR/opj_config_private.h"

if [ "${1:-}" = "--check" ]; then
	tmp=$(mktemp)
	trap 'rm -f "$tmp"' EXIT
	"$0" "$tmp"
	if cmp -s "$tmp" "$OUT"; then
		echo "opj_config_private.h: up to date"
		exit 0
	fi
	echo "opj_config_private.h: OUT OF DATE (run $0)" >&2
	diff -u "$OUT" "$tmp" >&2 || true
	exit 1
fi

if [ $# -ge 1 ]; then OUT=$1; fi

[ -f "$IN" ] || { echo "missing $IN" >&2; exit 1; }
[ -f "$VARS" ] || { echo "missing $VARS" >&2; exit 1; }

awk -v varsfile="$VARS" '
function trim(s) { sub(/^[ \t]+/, "", s); sub(/[ \t]+$/, "", s); return s }
function val(name) { return (name in V) ? V[name] : "" }
BEGIN {
	while ((getline line < varsfile) > 0) {
		sub(/\r$/, "", line)
		if (line ~ /^[ \t]*#/ || line ~ /^[ \t]*$/) continue
		i = index(line, "=")
		if (i == 0) continue
		name = trim(substr(line, 1, i - 1))
		V[name] = trim(substr(line, i + 1))
	}
	close(varsfile)
}
{
	line = $0
	# substitute @VAR@ (CMake does this everywhere, including comments)
	while (match(line, /@[A-Za-z0-9_]+@/)) {
		name = substr(line, RSTART + 1, RLENGTH - 2)
		line = substr(line, 1, RSTART - 1) val(name) substr(line, RSTART + RLENGTH)
	}
	# #cmakedefine NAME [value]  /  #cmakedefine01 NAME
	if (line ~ /^[ \t]*#cmakedefine01[ \t]/) {
		rest = line
		sub(/^[ \t]*#cmakedefine01[ \t]+/, "", rest)
		name = rest
		sub(/[ \t].*$/, "", name)
		printf "#define %s %d\n", name, (val(name) == "" ? 0 : 1)
		next
	}
	if (line ~ /^[ \t]*#cmakedefine[ \t]/) {
		rest = line
		sub(/^[ \t]*#cmakedefine[ \t]+/, "", rest)
		name = rest
		sub(/[ \t].*$/, "", name)
		value = trim(substr(rest, length(name) + 1))
		if (val(name) != "") {
			if (value == "") value = val(name)
			printf "#define %s %s\n", name, value
		} else {
			printf "/* #undef %s */\n", name
		}
		next
	}
	print line
}
' "$IN" > "$OUT"
