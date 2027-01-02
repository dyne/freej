#!/usr/bin/env bash
set -euo pipefail

previous=${1:?expected previous tag}
version=${2:?expected release version}
packages=$(realpath -- "${3:?expected artifact directory}")
tag=v$version
stable='^[0-9]+\.[0-9]+\.[0-9]+$'
[[ ${previous#v} =~ $stable && $version =~ $stable && $previous != "$tag" ]]
[[ $(git rev-parse HEAD) == "${GITHUB_SHA:?}" ]]
git merge-base --is-ancestor "$previous" HEAD

# An old workflow rerun can finish after a later master release.
latest=$(gh api "repos/$GITHUB_REPOSITORY/releases/latest" --jq .tag_name)
if [[ $latest != "$tag" ]] && git merge-base --is-ancestor HEAD "refs/tags/$latest"; then
    echo "A later release ($latest) already includes this commit."
    exit 0
fi
if git show-ref --verify --quiet "refs/tags/$tag"; then
    [[ $(git rev-parse "$tag^{commit}") == "$GITHUB_SHA" ]] || {
        echo "$tag already belongs to a different commit" >&2
        exit 1
    }
fi

linux_asset=freej-linux-amd64-static.tar.gz
windows_setup="freej-$version-windows-x86_64-setup.exe"
windows_sdk="freej-$version-windows-x86_64-sdk.zip"
wasi_asset=freej-wasi-web.tar.gz
assets=("$linux_asset" "$windows_setup" "$windows_sdk")
for arch in amd64 arm64; do
    asset="freej-ubuntu-24.04-$arch-dynamic.deb"
    [[ $(dpkg-deb -f "$packages/$asset" Package) == freej ]]
    [[ $(dpkg-deb -f "$packages/$asset" Architecture) == "$arch" ]]
    [[ $(dpkg-deb -f "$packages/$asset" Version) == "$version" ]]
    (cd "$packages" && sha256sum -- "$asset" | cmp - "$asset.sha256")
    assets+=("$asset")
done
assets+=("$wasi_asset")
for arch in arm64 riscv64; do
    asset="freej-linux-$arch-static.tar.gz"
    (cd "$packages" && sha256sum -- "$asset" | cmp - "$asset.sha256")
    [[ $(tar -xOzf "$packages/$asset" freej/VERSION) == "$version" ]]
    assets+=("$asset")
done
static_version=$(tar -xOzf "$packages/$linux_asset" freej/VERSION)
[[ $static_version == "$version" ]]
(
    cd "$packages"
    test -s "$windows_setup"
    # Match the exact Setup that passed the Windows consumer job.
    sha256sum -- "$windows_setup" | cmp - windows-setup.sha256
    test -s "$windows_sdk"
    sha256sum -- "$windows_sdk" | cmp - "$windows_sdk.sha256"
    test -s "$wasi_asset"
    sha256sum -- "$wasi_asset" | cmp - "$wasi_asset.sha256"
    sha256sum -- "${assets[@]}" > SHA256SUMS
)

# Only resume a draft created for this candidate. Published assets are final.
releases=$(gh api --paginate "repos/$GITHUB_REPOSITORY/releases?per_page=100" \
    --jq ".[] | select(.tag_name == \"$tag\") | [.draft,.target_commitish] | @tsv")
case $releases in
    false$'\t'*) [[ $(git rev-parse "$tag^{commit}") == "$GITHUB_SHA" ]]; exit 0 ;;
    true$'\t'"$GITHUB_SHA"|'') ;;
    *) echo "Conflicting release draft for $tag" >&2; exit 1 ;;
esac

notes=$(mktemp)
{
    gh api --method POST "repos/$GITHUB_REPOSITORY/releases/generate-notes" \
        -f tag_name="$tag" -f target_commitish="$GITHUB_SHA" \
        -f previous_tag_name="$previous" --jq .body
    printf '\n[Embed FreeJ in a Windows app](%s/%s/blob/%s/doc/windows-sdk/README.md) with the x64 SDK ZIP. FreeJ is licensed under GPL-3.0-or-later.\n' \
        "$GITHUB_SERVER_URL" "$GITHUB_REPOSITORY" "$GITHUB_SHA"
    printf "\n[Run FreeJ in the browser](%s/%s/blob/%s/website/live/README.md) with \`freej-wasi-web.tar.gz\`.\n" \
        "$GITHUB_SERVER_URL" "$GITHUB_REPOSITORY" "$GITHUB_SHA"
    printf '\n<details><summary>Commits since %s</summary>\n\n' "$previous"
    git log --no-merges --reverse --format='- %s (%h)' "$previous..$GITHUB_SHA"
    printf '\n</details>\n'
    printf "\n[Build and test results](%s/%s/actions/runs/%s) for commit \`%s\`.\n" \
        "$GITHUB_SERVER_URL" "$GITHUB_REPOSITORY" "$GITHUB_RUN_ID" "$GITHUB_SHA"
} > "$notes"
if [[ -z $releases ]]; then
    gh release create "$tag" --draft --target "$GITHUB_SHA" --title "FreeJ $version" --notes-file "$notes"
fi
(
    cd "$packages"
    gh release upload "$tag" "${assets[@]}" SHA256SUMS --clobber --repo "$GITHUB_REPOSITORY"
)
gh release edit "$tag" --draft=false --notes-file "$notes" --latest
