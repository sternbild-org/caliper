"""Check recipe syntax and literal references without executing any command.

Each fence uses the declarations in its own checkout. Invalid input raises
ValueError for the dispatcher to report with the page and fence line.
"""

import re
import shlex
import subprocess
import tomllib
from pathlib import Path

from tools.docs.check_doc_references import check_repo_path
from tools.registry import registry_commands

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


def session_commands(root):
    """Use the registry generator to expand argument schemas, including shared fragments."""
    with (root / registry_commands.SOURCE_REL).open("rb") as source:
        data = registry_commands.attach(root, tomllib.load(source))
    groups = {}
    for command in registry_commands.build(data):
        groups.setdefault(command.group, {})[command.verb] = command.args["properties"]
    return groups


def check_call(groups, args):
    """Only a declared session group identifies a call that the registry can check."""
    if not args or args[0] not in groups:
        return False
    group, *tail = args
    if not tail or tail == ["--help"]:
        return True
    verb, *arguments = tail
    if verb not in groups[group]:
        raise ValueError(f"unknown Caliper CLI command {group} {verb}")

    options = {}
    for name, schema in groups[group][verb].items():
        boolean = schema.get("type") == "boolean"
        options["--" + name] = not boolean
        if boolean:
            options["--no-" + name] = False

    words = iter(arguments)
    for word in words:
        flag, equal, value = word.partition("=")
        if flag not in options:
            raise ValueError(f"unknown Caliper CLI option {flag} for {group} {verb}")
        if options[flag]:
            if not equal:
                value = next(words, "")
            if not value or value.startswith("--"):
                raise ValueError(f"{flag} needs a value")
        elif equal:
            raise ValueError(f"{flag} takes no value")
    return True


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
    groups = None
    checked = True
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
            if groups is None:
                groups = session_commands(root)
            if not check_call(groups, words[1:]):
                checked = False
    return checked
