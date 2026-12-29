#!/bin/sh
# Stands in for the claude command in the tests of Mind. What it answers depends on the words.
say() { printf '{"type":"result","subtype":"success","is_error":false,"stop_reason":"end_turn","result":"%s"}\n' "$1"; }
fail() { printf '{"type":"result","subtype":"success","is_error":true,"stop_reason":"stop_sequence",%s,"result":"%s"}\n' "$1" "$2"; }
IFS= read -r line || exit 0
echo '{"type":"system","subtype":"init"}'
[ -n "$CLAUDECODE$CLAUDE_CONFIG_DIR$ANTHROPIC_API_KEY" ] && { fail '"api_error":"x"' "environment not cleaned"; exit 1; }
case $line in
	*slow*) sleep 1; say '[{\"tool\":\"write\",\"cell\":\"A1\",\"digit\":1}]' ;;
	*two*) say '[{\"tool\":\"undo\"},{\"tool\":\"write\",\"cell\":\"B6\",\"digit\":3}]' ;;
	*été*) say '[{\"tool\":\"undo\"}]' ;;
	*copied*) say '[{\"tool\":{\"const\":\"undo\"}}]' ;;
	*chatter*) say '[]' ;;
	*invented*) say '[{\"tool\":\"undo\"},{\"tool\":\"rm\"}]' ;;
	*prose*) say 'Sure! [] is what I would do.' ;;
	*signedout*) fail '"api_error":"no_credential"' 'Not logged in' ;;
	*offline*) fail '"api_error":"connection_failed"' 'Connection refused' ;;
	*limit*) fail '"api_error_status":429' 'Too much' ;;
	*dies*) exit 3 ;;
	*hangs*) sleep 30 ;;
esac
cat >/dev/null
