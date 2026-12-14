#!/usr/bin/env bash
# This file is part of the Spring engine (GPL v2 or later), see LICENSE.html
# Build a single trial executable. See PGO.md for native training and layout.
set -euo pipefail
die() { echo "$*" >&2; exit 1; }
[[ $# == 4 ]] || die "usage: $0 generate|use platform legacy|headless trial-directory"
phase=$1 platform=$2 variant=$3 trial=$(realpath "$4")
case "$platform" in amd64-windows|amd64-linux|arm64-linux) ;; *) die "unknown platform" ;; esac
case "$variant" in legacy|headless) ;; *) die "unknown engine variant" ;; esac
cd "$(dirname "$0")/.."
# shellcheck source=images_versions.sh
source docker-build-v2/images_versions.sh
image=ghcr.io/beyond-all-reason/recoil-build-$platform@${image_version[$platform]}
git diff --quiet HEAD --ignore-submodules=none || die "use a clean checkout"
modules=$(git submodule status --recursive)
if grep -Eq '^[-+U]' <<<"$modules"; then die "check submodule revisions"; fi
[[ -s $trial/corpus.txt ]] || die "missing training manifest"
key=$(git rev-parse HEAD)
key+=$(printf ' %s %s %s %s' "$image" "$variant" "$(git describe --always --tags --abbrev=7 --candidates=999)" "$(sha256sum < "$trial/corpus.txt")")
out=$trial/$phase
data=$trial/counters/build/out
case "$phase" in
	generate)
		[[ ! -e $trial/build-id ]] || die "use a new trial directory"
		mkdir "$trial/counters"
		;;
	use)
		[[ -f $trial/build-id && $(<"$trial/build-id") == "$key" ]] || die "profile identity mismatch"
		[[ -d $data ]] || die "expected GCOV_PREFIX/build/out"
		;;
	*) die "unknown phase" ;;
esac
# Ninja doesn't track .gcda changes. Refuse to reuse a previous object tree.
mkdir "$out"
if [[ $phase == use ]]; then
	(cd "$data" && find . -type f -name '*.gcda' -print0 | sort -z | xargs -0 -r sha256sum) > "$out/counters.sha256"
	[[ $(wc -l < "$out/counters.sha256") -gt 500 ]] || die "incomplete counters"
	for unit in Game GameServer LuaHandle; do
		grep -Eq "/${unit}[.]cpp([.](o|obj))?[.]gcda$" "$out/counters.sha256" || die "missing $unit counters"
	done
	(cd "$data" && find . -type f -name '*.gcda' -exec cp --parents -t "$out" {} +)
	(cd "$out" && sha256sum --quiet -c counters.sha256)
	sha256sum "$out/counters.sha256"
fi
echo "$key"
docker run --rm --pull=never --network none --user "$(id -u):$(id -g)" \
	-v /etc/passwd:/etc/passwd:ro -v /etc/group:/etc/group:ro \
	-v "$PWD:/build/src:ro" -v "$out:/build/out" -e CCACHE_DISABLE=1 \
	"$image" bash -euo pipefail -c '
	cd /build/out
	exe=spring
	[[ $2 == headless ]] && exe=spring-headless
	[[ $ENGINE_PLATFORM == amd64-windows ]] && exe+=.exe
	if [[ $1 == generate ]]; then
		export CFLAGS="-fprofile-generate -fprofile-update=prefer-atomic" LDFLAGS="-fprofile-generate"
		lto=OFF
		flags="-O3 -DNDEBUG"
	else
		export CFLAGS="-fprofile-use -fprofile-partial-training -fno-ipa-icf -Werror=coverage-mismatch"
		export LDFLAGS="-fprofile-use -fno-ipa-icf"
		lto=ON
		flags="-O3 -g -DNDEBUG"
	fi
	export CXXFLAGS="$CFLAGS"
	scripts=/build/src/docker-build-v2/scripts
	"$scripts/configure.sh" -DLTO="$lto" -DTRACY_ENABLE=OFF \
		-DCMAKE_C_FLAGS_RELWITHDEBINFO="$flags" -DCMAKE_CXX_FLAGS_RELWITHDEBINFO="$flags"
	ninja -t commands "engine-$2" > commands.txt
	if [[ $1 == use ]]; then
		grep -q "gcc-ar" commands.txt
		grep -q -- "-fno-fat-lto-objects" commands.txt
		link=$(grep -F " -o $exe " commands.txt | tail -1)
		[[ $link == *-flto=* && $link == *-fprofile-use* && $link == *-fno-ipa-icf* ]]
		if grep -q -- "--allow-multiple-definition" commands.txt; then exit 1; fi
	fi
	"$scripts/compile.sh" --target "engine-$2" basecontent --parallel "$3" 2>&1 | tee compile.log
	mkdir install
	cp "$exe" install/
	cp -r base install/
	if [[ $1 == use ]]; then
		if grep -E "(Game|GameServer|LuaHandle)[.]cpp.*Wmissing-profile|Wcoverage-mismatch|profile.*(mismatch|corrupt)" compile.log; then exit 1; fi
		"$scripts/split-debug-info.sh"
		test -s "install/${exe%.*}.dbg"
	fi
	sha256sum "install/$exe"
' bash "$phase" "$variant" "${JOBS:-6}"
if [[ $phase == generate ]]; then printf '%s\n' "$key" > "$trial/build-id"; fi
