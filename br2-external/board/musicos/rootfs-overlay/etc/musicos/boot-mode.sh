# Shared boot-stack mode selector (ADR-0098 / ADR-0100 Phase 4).
#
# Reads the first non-blank, non-comment line of /etc/musicos/frontend.mode.
# Only exact "legacy" or "split" is honoured; anything else - including a
# missing or unreadable file - falls back to "split" across every init script
# and musicos-shutdown so two player stacks can never start simultaneously.
musicos_boot_mode() {
	_mode=split
	if [ -r /etc/musicos/frontend.mode ]; then
		while IFS= read -r _line; do
			case "$_line" in
			'' | '#'*) continue ;;
			esac
			_mode="$_line"
			break
		done < /etc/musicos/frontend.mode
	fi
	case "$_mode" in
	legacy | split) ;;
	*) _mode=split ;;
	esac
	printf '%s\n' "$_mode"
}
