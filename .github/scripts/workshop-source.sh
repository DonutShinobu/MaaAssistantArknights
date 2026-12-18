#!/usr/bin/env bash
# Run the same merge twice. The publishing job never executes the merged project.
set -euo pipefail
[[ "$1" == build || "$1" == publish ]]
git clone --quiet --filter=blob:none --single-branch --branch "$WORKSHOP_BRANCH" --no-checkout --no-tags \
  "https://github.com/$GITHUB_REPOSITORY.git" source
cd source
[[ "$(git rev-parse HEAD)" == "$BASE" ]] || { echo "::error::Workshop branch changed during the build"; exit 1; }
git config user.name 'github-actions[bot]'
git config user.email '41898282+github-actions[bot]@users.noreply.github.com'
git remote add upstream "https://github.com/$UPSTREAM.git"
git fetch -q --filter=blob:none --no-tags upstream "refs/tags/$STABLE"
[[ "$(git rev-parse 'FETCH_HEAD^{commit}')" == "$REVISION" ]] || { echo "::error::Upstream tag changed"; exit 1; }

if ! git merge-base --is-ancestor "$REVISION" "$BASE"; then
  if ! git merge-tree --write-tree "$BASE" "$REVISION" > ../merge-result; then
    cat ../merge-result
    echo "::error::Resolve the merge on $WORKSHOP_BRANCH before retrying"
    exit 1
  fi
  git read-tree "$(head -n 1 ../merge-result)"
  # Upstream workflow changes require separate review and workflow permissions.
  git restore --staged --source="$BASE" -- .github/workflows
  merged=$(git commit-tree "$(git write-tree)" -p "$BASE" -p "$REVISION" -m "Merge upstream $STABLE into $WORKSHOP_BRANCH")
  git update-ref HEAD "$merged" "$BASE"
fi
tree=$(git rev-parse 'HEAD^{tree}')
echo "Source tree $tree"
if [[ "$1" == build ]]; then
  git checkout --quiet --force HEAD
  echo "tree=$tree" >> "$GITHUB_OUTPUT"
else
  [[ "$tree" == "$EXPECTED_TREE" ]] || { echo "::error::Source no longer matches the build"; exit 1; }
  git push origin "HEAD:refs/heads/$WORKSHOP_BRANCH"
fi
