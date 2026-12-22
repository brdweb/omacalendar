# bash completion for omacalendarctl
_omacalendarctl() {
  local cur prev
  cur=${COMP_WORDS[COMP_CWORD]}
  prev=${COMP_WORDS[COMP_CWORD-1]}
  case "${prev}" in
    --timeout|--days|--calendar|--attendee|--from|--to|--limit|--list|--query|--due|--time|--priority|--repeat|--notes|--recurrence-id) return ;;
    --scope) COMPREPLY=($(compgen -W "series occurrence" -- "${cur}")); return ;;
    --duplicates) COMPREPLY=($(compgen -W "skip copy replace" -- "${cur}")); return ;;
    --copy-to) COMPREPLY=($(compgen -f -- "${cur}")); return ;;
  esac
  if [[ "${cur}" == -* ]]; then
    COMPREPLY=($(compgen -W "--help --version --timeout --params-stdin --watch --json --days --calendar --no-reminder --copy-to --attendee --from --to --limit --all --list --query --due --time --priority --repeat --notes --reopen --scope --recurrence-id --duplicates" -- "${cur}"))
    return
  fi
  local i word
  for ((i = 1; i < COMP_CWORD; i++)); do
    word=${COMP_WORDS[i]}
    case "${word}" in
      --timeout|--days|--calendar|--copy-to|--attendee|--from|--to|--limit|--list|--query|--due|--time|--priority|--repeat|--notes|--scope|--recurrence-id|--duplicates) ((i++)) ;;
      -*) ;;
      import|export) COMPREPLY=($(compgen -f -- "${cur}")); return ;;
      rsvp)
        if (( i == COMP_CWORD - 2 )); then
          COMPREPLY=($(compgen -W "accept tentative decline" -- "${cur}"))
        fi
        return ;;
      *) return ;;
    esac
  done
  local methods
  methods=$(omacalendarctl methods 2>/dev/null)
  COMPREPLY=($(compgen -W "today next agenda add search tasks task-add task-done invitations rsvp status import export sync methods backup ${methods}" -- "${cur}"))
}
complete -F _omacalendarctl omacalendarctl
