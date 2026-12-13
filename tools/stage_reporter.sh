# Sourced by both packagers. Never ship a fixture executable or a partial helper.
check_windows_imports() {
    local file="$1" imports
    imports="$("${WIN64_OBJDUMP:-x86_64-w64-mingw32-objdump}" -p "$file" |
        awk '/DLL Name:/ { print tolower($3) }')" || return 1
    if [[ -z "$imports" ]] || grep -Eq '^(libwinpthread|libgcc_s|libstdc\+\+|libssp|libgomp)[^/]*\.dll$' <<<"$imports"; then
        printf 'Invalid or non-standalone Win64 binary %s\nImports:\n%s\n' "$file" "$imports" >&2
        return 1
    fi
}

stage_reporter() {
    local target="$1" version="$2" platform="$3" source_dir exe
    case "$platform" in
        win64) source_dir="${SJ_REPORTER_DIR:-$ROOT_DIR/lib/win64/StarveJIT}"
               exe=StarveJITReporter.exe ;;
        linux) source_dir="${SJ_REPORTER_LINUX_DIR:-$ROOT_DIR/lib/StarveJIT}"
               exe=starvejit-reporter ;;
        *) return 1 ;;
    esac
    if [[ ! -s "$source_dir/dsn.txt" || ! -s "$source_dir/$exe" ||
          ! -s "$source_dir/reporter.version" ||
          "$(tr -d '\r\n' < "$source_dir/reporter.version")" != "$version" ]] ||
       ! [[ "$(tr -d '\r' < "$source_dir/dsn.txt")" =~ ^https://[a-zA-Z0-9]+@[a-zA-Z0-9.-]+(:[0-9]{1,5})?/[0-9]+$ ]] ||
       grep -aq 'SJ_TEST_SOCKET\|SJ_TEST_LOCALAPPDATA' "$source_dir/$exe"; then
        echo "Invalid $platform reporter for $version. Build the production reporter before packaging." >&2
        return 1
    fi
    if [[ "$platform" == win64 ]]; then check_windows_imports "$source_dir/$exe" || return 1; fi
    mkdir -p "$target/StarveJIT"
    install -m 755 "$source_dir/$exe" "$target/StarveJIT/"
    install -m 644 "$source_dir"/{dsn.txt,reporter.version} "$target/StarveJIT/"
}
