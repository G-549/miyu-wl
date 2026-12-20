# bash completion for miyu-wl
_miyu_wl() {
	local cur prev opts
	COMPREPLY=()
	cur="${COMP_WORDS[COMP_CWORD]}"
	prev="${COMP_WORDS[COMP_CWORD-1]}"
	opts="-w --width -h --height -r --refresh -k --keymap-dir -s --startup --socket --log-level --no-keys --check-keymaps -V --version --help"
	case "$prev" in
	-k|--keymap-dir) COMPREPLY=( $(compgen -d -- "$cur") ); return ;;
	--log-level) COMPREPLY=( $(compgen -W "quiet error info debug" -- "$cur") ); return ;;
	esac
	COMPREPLY=( $(compgen -W "$opts" -- "$cur") )
}
complete -F _miyu_wl miyu-wl
