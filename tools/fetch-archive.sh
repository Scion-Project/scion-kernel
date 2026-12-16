# SPDX-License-Identifier: MIT-0
# tools/fetch-archive.sh: fetch_archive FILE URL SHA256 [DIR], for the build scripts that fetch a source archive (sourced:
# mk-brcmfmac.sh, mk-ath11k.sh). FILE, in the current directory, ends up with exactly SHA256, or the caller stops with a
# sentence saying why.
#   - a FILE already there is kept only if its SHA-256 is right; one that is not (a download cut short, a mirror's
#     error page) is said, removed and fetched again. It used to be kept: every later run stopped at the check, and on a
#     Mac (shasum -s) without a word.
#   - DIR (optional): another build directory that may hold the same archive (mk-brcmfmac.sh takes mk-ath11k.sh's); its
#     copy is used only if its SHA-256 is right.
#   - the download goes to FILE.part and becomes FILE only once its SHA-256 is right; a wrong one is removed.
# tools/fetch-archive-test.sh runs it with a pretend curl.
archive_sha256() {
	if command -v sha256sum > /dev/null 2>&1 && sha256sum --version 2> /dev/null | grep -q GNU; then
		sha256sum < "$1" | cut -d' ' -f1
	else
		shasum -a 256 < "$1" | cut -d' ' -f1
	fi
}

fetch_archive() {
	_fa_file=$1 _fa_url=$2 _fa_sha=$3 _fa_dir=${4:-}
	if [ -f "$_fa_file" ]; then
		_fa_got=$(archive_sha256 "$_fa_file")
		[ "$_fa_got" = "$_fa_sha" ] && return 0
		echo "fetch-archive: $_fa_file is here but its SHA-256 is $_fa_got, not $_fa_sha (a download cut short?): fetched again" >&2
		rm -f "$_fa_file"
	fi
	if [ -n "$_fa_dir" ] && [ -f "$_fa_dir/$_fa_file" ] && [ "$(archive_sha256 "$_fa_dir/$_fa_file")" = "$_fa_sha" ]; then
		ln "$_fa_dir/$_fa_file" "$_fa_file" 2> /dev/null || cp "$_fa_dir/$_fa_file" "$_fa_file" || return 1
		return 0
	fi
	rm -f "$_fa_file.part"
	if ! curl -sL --fail -o "$_fa_file.part" "$_fa_url"; then
		rm -f "$_fa_file.part"
		echo "fetch-archive: could not download $_fa_url" >&2
		return 1
	fi
	_fa_got=$(archive_sha256 "$_fa_file.part")
	if [ "$_fa_got" != "$_fa_sha" ]; then
		rm -f "$_fa_file.part"
		echo "fetch-archive: $_fa_url gave an archive whose SHA-256 is $_fa_got, not $_fa_sha: removed; try again later" >&2
		return 1
	fi
	mv -f "$_fa_file.part" "$_fa_file"
}
