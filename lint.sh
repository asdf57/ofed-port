#!/bin/bash
#
# Check the format (shfmt) and the code (shellcheck) of every shell script
# that git tracks. Both tools run from pinned docker images; the shfmt options
# come from .editorconfig.
#
# Usage:
#   ./lint.sh
#
# Outputs:
#   the shfmt diffs and the shellcheck findings on stdout;
#   exit status 0 if there are none, 1 if there are
#

set -euo pipefail

SHFMT_IMAGE=mvdan/shfmt:v3.10.0
SHELLCHECK_IMAGE=koalaman/shellcheck:v0.10.0
PLATFORM=linux/amd64 # the images are amd64; on Apple silicon they run under emulation

# Print the absolute path of the directory that holds this script.
script_directory() {
    if ! cd "$(dirname "$0")"; then
        exit 1
    fi
    pwd
}

repo_dir=$(script_directory)

# Succeed if the first line of file $1 is a sh or bash shebang.
has_shell_shebang() {
    local first_line
    first_line=$(head -n 1 "$1")
    case "$first_line" in
        '#!/bin/bash'* | '#!/bin/sh'* | '#!/usr/bin/env bash'* | '#!/usr/bin/env sh'*)
            return 0
            ;;
    esac
    return 1
}

# Set scripts to the tracked files that are shell scripts, relative to the repo.
find_scripts() {
    local path
    scripts=()
    while IFS= read -r path; do
        if [ -f "$repo_dir/$path" ] && has_shell_shebang "$repo_dir/$path"; then
            scripts+=("$path")
        fi
    done < <(git -C "$repo_dir" ls-files)
}

# Run an image with the repo mounted read-only at /mnt as the working directory.
run_in_image() {
    docker run --rm \
        --platform "$PLATFORM" \
        --volume "$repo_dir":/mnt:ro \
        --workdir /mnt \
        "$@"
}

# Print the format changes that shfmt wants; fail if there are any.
run_shfmt() {
    echo "==> shfmt"
    run_in_image "$SHFMT_IMAGE" -d "${scripts[@]}"
}

# Print the shellcheck findings; fail if there are any.
run_shellcheck() {
    echo "==> shellcheck"
    run_in_image "$SHELLCHECK_IMAGE" "${scripts[@]}"
}

# --- main -------------------------------------------------------------------

find_scripts
if [ "${#scripts[@]}" -eq 0 ]; then
    echo "no shell scripts found" >&2
    exit 1
fi
echo "checking ${#scripts[@]} scripts"

status=0
if ! run_shfmt; then
    status=1
fi
if ! run_shellcheck; then
    status=1
fi

if [ "$status" -eq 0 ]; then
    echo "==> no problems"
else
    echo "==> problems found (see above)" >&2
fi
exit "$status"
