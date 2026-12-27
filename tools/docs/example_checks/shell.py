"""Check recipe syntax and literal references without executing any command.

Each fence uses the declarations in its own checkout. Invalid input raises
ValueError for the dispatcher to report with the page and fence line.
"""

import json
import re
import shlex
import subprocess
from pathlib import Path

from tools.docs.check_doc_references import COMMAND_TABLE_REL, check_repo_path
from tools.docs.readers import cli

LANGUAGES = {"sh", "bash", "bat", "text", "none"}


def commands(body):
    """Split logical lines at shell operators. Keep quoted arguments together."""
    for line in body.replace("\\\n", "").splitlines():
        lexer = shlex.shlex(line, posix=True, punctuation_chars=True)
        lexer.whitespace_split = True
        words = []
        for word in lexer:
            # A quoted command substitution is one word to shlex.
            if word.startswith("$(") and word.endswith(")"):
                yield from commands(word[2:-1])
            if word and not word.strip(lexer.punctuation_chars):
                if words:
                    yield words
                    words = []
            else:
                words.append(word)
        if words:
            yield words


def session_options(root, group, args):
    """Session verbs and their flags come from the same descriptors as Caliper CLI."""
    table = json.loads((root / COMMAND_TABLE_REL).read_text(encoding="utf-8"))
    verbs = {row["name"].partition(".")[2]: row["args"] for row in table["commands"]
             if row["name"].startswith(group + ".")}
    if not verbs:
        raise ValueError(f"unknown Caliper CLI command {group!r}")
    if not args or args[0] == "--help":
        return {}
    verb = args.pop(0)
    if verb not in verbs:
        raise ValueError(f"unknown Caliper CLI command {group} {verb}")
    options = {}
    for name, schema in verbs[verb]["properties"].items():
        boolean = schema.get("type") == "boolean"
        options["--" + name] = not boolean
        if boolean:
            options["--no-" + name] = False
    return options


def option_values(forms):
    # Brackets denote optional words. Only a placeholder immediately after a
    # flag is its value. In [--flag <dir>]... the entire option repeats,
    # while <feature>... denotes separate operands.
    options = {}
    for form in forms:
        words = form.split()
        for i, word in enumerate(words):
            flag = word.strip("[]")
            if flag.startswith("--"):
                following = words[i + 1] if i + 1 < len(words) else ""
                options[flag] = following.startswith("<") and ">..." not in following
    return options


def split_arguments(args, options):
    flags = set()
    operands = []
    arguments = iter(args)
    for arg in arguments:
        if not arg.startswith("-") or arg == "-":
            operands.append(arg)
            continue
        flag, equal, value = arg.partition("=")
        if flag not in options:
            raise ValueError(f"unknown Caliper CLI option {flag}")
        flags.add(flag)
        if options[flag]:
            if not equal:
                value = next(arguments, "")
            if not value or value.startswith("--"):
                raise ValueError(f"{flag} needs a value")
        elif equal:
            raise ValueError(f"{flag} takes no value")
    return flags, operands


def check_call(root, args):
    """Resolve the command and its options against the declared invocations."""
    usage = [line.removeprefix("caliper ") for line, in cli.read("usage", root).rows]
    # Session commands always start with the group. For the app, options
    # such as --instruments can precede a subcommand.
    first = args[0] if args else ""
    if first and not first.startswith("-") and not any(line.split()[0] == first for line in usage):
        forms = [line for line in usage if line.startswith("<group> <verb>")]
        tail = args[1:]
        options = session_options(root, first, tail)
        _, operands = split_arguments(tail, options | option_values(forms))
        if not forms or operands:
            raise ValueError(f"invalid session command: {first} {' '.join(operands)}")
        return

    flags, operands = split_arguments(args, option_values(usage))
    name = operands.pop(0) if operands else ""
    if name:
        forms = [line for line in usage if line.split()[0] == name]
    else:
        forms = [line for line in usage if line.startswith(("[", "--"))]
    if not forms:
        raise ValueError(f"unknown Caliper CLI command {name!r}")
    invalid = flags - option_values(forms).keys()
    if invalid:
        raise ValueError(f"unknown option {min(invalid)} for caliper {name}")
    # Only flags outside brackets in every form are mandatory.
    required = set.intersection(*({w for w in form.split() if w.startswith("--")} for form in forms))
    if missing := required - flags:
        raise ValueError(f"caliper {name} needs {min(missing)}")

    # A bracketed choice in the synopsis declares the allowed actions.
    actions = re.findall(r"(?:\[|\| )([a-z][\w-]*)\b", " ".join(forms))
    if actions and operands and operands[0] not in actions:
        raise ValueError(f"unknown action {operands[0]!r} for caliper {name}")


def validate(fence, root):
    if fence.state != "recipe":
        return False

    # A placeholder denotes one argument, not a shell redirection.
    body = re.sub(r"<[A-Za-z][\w .-]*>", "placeholder", fence.body)
    if fence.language in {"sh", "bash"}:
        # Read syntax only. Do not inherit startup files such as BASH_ENV.
        result = subprocess.run([fence.language, "-n"], env={}, input=body + "\n",
                                text=True, capture_output=True)
        if result.returncode:
            raise ValueError(result.stderr.strip())
    for words in commands(body):
        for word in words:
            # Options and environment assignments can carry repository paths.
            value = word.split("=", 1)[-1].removeprefix("$PWD/").removeprefix("./")
            error = check_repo_path(root, value)
            if error:
                raise ValueError(error)
        while words and (words[0] == "$" or re.match(r"\w+=", words[0])):
            words.pop(0)
        if words and (Path(words[0]).name == "caliper" or words[0] in {"$CALIPER", "${CALIPER}"}):
            check_call(root, words[1:])
    return True
