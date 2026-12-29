#!/bin/sh
# Zenity 4.0.1 rejects unsupported options for directory dialogs with status 255.
for option do
    case "$option" in
        --file-selection) selection=yes ;;
        --directory) directory=yes ;;
        --title=*) title=${option#--title=} ;;
        --filename=*) start=${option#--filename=} ;;
        *) echo "$option is not supported for this dialog" >&2; exit 255 ;;
    esac
done
[ "$selection" = yes ] && [ "$directory" = yes ] || exit 255
case "$start" in
    "/Project Files/") printf '/%s/Project Files\n' "$title" ;;
    /cancel/) exit 1 ;;
    /error/) exit 255 ;;
    *) exit 255 ;;
esac
