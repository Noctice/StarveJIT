# Sourced by both release packagers. Optional for Linux-only build machines.
stage_reporter() {
    local target="$1" version="$2"
    local source_dir="${SJ_REPORTER_DIR:-$ROOT_DIR/lib/win64/StarveJIT}"
    if [[ ! -d "$source_dir" && -z "${SJ_REPORTER_DIR:-}" ]]; then
        echo "Windows reporter not built, packaging runtime only."
        return
    fi
    if [[ ! -s "$source_dir/dsn.txt" || ! -s "$source_dir/StarveJITReporter.exe" ||
          ! -s "$source_dir/LICENSE-sentry.txt" || ! -s "$source_dir/reporter.version" ||
          "$(tr -d '\r\n' < "$source_dir/reporter.version")" != "$version" ]]; then
        echo "Incomplete or mismatched Windows reporter. Run tools/build_reporter.ps1 for $version." >&2
        return 1
    fi
    mkdir -p "$target/StarveJIT"
    cp "$source_dir"/{StarveJITReporter.exe,dsn.txt,LICENSE-sentry.txt,reporter.version} "$target/StarveJIT/"
}
