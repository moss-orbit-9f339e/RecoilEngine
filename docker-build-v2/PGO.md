# Profile-guided engine trial

This opt-in experiment builds one executable with GCC. It needs the CMake IPO
fix from #3465, a clean, full clone with tags and recursive submodules, Linux
Docker with the repository image cached, and a native training host. Leave the
ordinary packages and Tracy available as controls. The script never publishes.

## Example for a Linux headless worker

Run from the repository root. Use a fresh directory outside the checkout.
The example uses the seeded scenario already in CI, which runs for about
2,200 frames with LuaUI disabled. It exercises the pipeline. For a release
trial, pin representative gameplay as well.

```bash
set -euo pipefail
platform=amd64-linux
source docker-build-v2/images_versions.sh
docker pull "ghcr.io/beyond-all-reason/recoil-build-$platform@${image_version[$platform]}"
trial=$(mktemp -d)
game='Beyond All Reason test-30770-4e0b241'
map='Jade Empress 1.41'
sed -e "s/@VERSION@/${game##* }/g" -e "s/@MAPNAME@/$map/g" \
    test/synctest/synctest-startscript.txt > "$trial/start.txt"
sha256sum < "$trial/start.txt" > "$trial/corpus.txt"
docker-build-v2/pgo.sh generate "$platform" headless "$trial"

# BASE is the extracted ordinary package from the same revision and target.
# Fetch the pinned inputs into a fresh write directory.
mkdir "$trial/bar-data"
PRD_RAPID_USE_STREAMER=false \
PRD_RAPID_REPO_MASTER=https://repos-cdn.beyondallreason.dev/repos.gz \
PRD_HTTP_SEARCH_URL=https://files-cdn.beyondallreason.dev/find \
    "$BASE/pr-downloader" --filesystem-writepath "$trial/bar-data" \
    --download-game "$game" --download-map "$map"
mkdir "$trial/train"
cp -a "$BASE/." "$trial/train/"
cp -r "$trial/generate/install/." "$trial/train/"
export GCOV_PREFIX="$trial/counters" GCOV_PREFIX_STRIP=0
"$trial/train/spring-headless" --isolation --write-dir "$trial/bar-data" "$trial/start.txt"
unset GCOV_PREFIX GCOV_PREFIX_STRIP
jq -e '.digest | length > 0' "$trial/bar-data/synctest_synchash.json"
docker-build-v2/pgo.sh use "$platform" headless "$trial"
```

For a replay trial, use the same recipe with the chosen platform and
`legacy` for the GUI. Pin the replay, game and map hashes, settings, runner
and frame range in corpus.txt before generation. On the native host, overlay
the generated executable and base files on the matching package. Play the
pinned demos sequentially with the same counter directory, an isolated write
directory per demo and a normal exit after the required interval. Check the
log and end frame each time. A killed process may lose counters. Discard
partial runs. Windows training uses a native absolute GCOV_PREFIX and
GCOV_PREFIX_STRIP=0. Transfer the resulting build/out tree under counters/
without changing its relative paths. Cross-compiling happens on Linux.

## CI handoff and acceptance

* Transfer build-id, corpus.txt and the counter directory as a single
  integrity-checked artifact from the trusted training run. Verify its digest
  before consumption. Keep the build and training jobs free of release
  credentials. Recreate the same checkout, tags and target on the use worker.
  Use a new trial for every candidate, including after code or compiler changes.
* Set JOBS to control Ninja. Budget the LTO link separately. The two phases
  use the same paths inside Docker. Fresh outputs and disabled ccache force
  actual recompilation. Keep missing-profile diagnostics visible. Inspect
  use/compile.log and use/counters.sha256 for unexpected omissions. Only a
  subset of translation units is normally present. Never suppress mismatches.
* Look in use/install for the executable, matching .dbg and base content.
  Check a known source address with a recent addr2line, and verify a real
  stack. When staging the candidate replace the executable and its symbols
  together, before computing package checksums. Keep the other targets intact.
* Check the actual candidate against the ordinary build on independent
  replays and all supported platforms, including arm64. Compare checksum
  coverage and values, simulation cost, rendered FPS and tail frame times.
  A headless run cannot qualify a GUI. Fall back to the ordinary package
  on missing evidence, a regression or any sync difference.
