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
from tools.registry import registry_cli, registry_commands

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


def option_value(flag, takes_value, equal, value, words):
    if not takes_value:
        if equal:
            raise ValueError(f"{flag} takes no value")
        return None
    if not equal:
        value = next(words, "")
    if not value or value.startswith("--"):
        raise ValueError(f"{flag} needs a value")
    return value


def check_session(groups, args):
    group, *tail = args
    if not tail or tail == ["--help"]:
        return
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
        option_value(flag, options[flag], equal, value, words)


def check_value(flag, option, value):
    """Only explicit constraints limit a value. A placeholder or default does not."""
    if "enum" in option and value not in option["enum"]:
        raise ValueError(f"{flag} expects one of {', '.join(option['enum'])}")
    if "minimum" in option or "maximum" in option:
        if not re.fullmatch(r"-?[0-9]+", value):
            raise ValueError(f"{flag} needs an integer")
        number = int(value)
        if number < option.get("minimum", number) or number > option.get("maximum", number):
            raise ValueError(f"{flag} value {value} is outside the declared range")


def invocation_arguments(options, args):
    """Options can precede the command. Consume their values before selecting a verb."""
    aliases = {alias: flag for flag, spec in options.items() for alias in spec.get("aliases", [])}
    flags = set()
    operands = []
    words = iter(args)
    for word in words:
        if not word.startswith("-") or word == "-":
            operands.append(word)
            continue
        name, equal, value = word.partition("=")
        flag = aliases.get(name, name)
        if flag not in options:
            raise ValueError(f"unknown Caliper CLI option {name}")
        option = options[flag]
        value = option_value(flag, "value" in option, equal, value, words)
        if value is not None:
            check_value(flag, option, value)
        flags.add(flag)
    return flags, operands


def operands_fit(options, parts, operands):
    arguments = [part for part in parts if part not in options]
    required = sum(not part.startswith("[") for part in arguments)
    variadic = any("..." in part for part in arguments)
    return len(operands) >= required and (variadic or len(operands) <= len(arguments))


def check_invocation(cli, args):
    options = cli["options"]
    flags, operands = invocation_arguments(options, args)
    verb = operands.pop(0) if operands else ""
    if verb.startswith("$"):
        # The shell supplies this command at run time.
        return False
    invocations = cli["entries"].values()
    entries = [entry for entry in invocations
               if verb == entry["verb"] or verb in entry.get("aliases", [])]
    if not entries:
        raise ValueError(f"unknown Caliper CLI command {verb}")
    # Help is both an invocation and an option. It needs no operands or required flags.
    standalone = flags.intersection(row["verb"] for row in invocations)
    # A required flag, and then the operands, select the form of the same verb.
    forms = [row for row in entries if set(row.get("required", [])) <= flags]
    if not forms and not standalone:
        missing = set(entries[0]["required"]) - flags
        raise ValueError(f"caliper {verb} needs {min(missing)}")
    entry = max(forms or entries,
                key=lambda row: (len(row.get("required", [])), operands_fit(options, row["parts"], operands)))
    if actions := entry.get("actions"):
        action = operands.pop(0) if operands else next(k for k, v in actions.items() if v.get("default"))
        if action not in actions:
            raise ValueError(f"unknown Caliper CLI command {verb} {action}")
        verb += " " + action
        entry = actions[action]

    parts = entry["parts"]
    allowed = options.keys() & parts
    for flag in flags & allowed:
        allowed.update(options[flag].get("children", []))
    if extra := flags - allowed - standalone:
        raise ValueError(f"unknown Caliper CLI option {min(extra)} for caliper {verb}".rstrip())
    if standalone:
        return True
    if not operands_fit(options, parts, operands):
        raise ValueError(f"wrong number of operands for caliper {verb}".rstrip())
    return True


def validate(fence, root):
    if fence.state != "recipe":
        return False

    # A placeholder denotes one argument, not a shell redirection.
    body = re.sub(r"<[A-Za-z][\w .-]*>", "placeholder", fence.body)
    if fence.language in {"sh", "bash"}:
        # Read syntax only. Do not inherit startup files such as BASH_ENV.
        result = subprocess.run([fence.language, "-n"], check=False, env={}, input=body + "\n",
                                text=True, capture_output=True)
        if result.returncode:
            raise ValueError(result.stderr.strip())
    groups = cli = None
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
            args = words[1:]
            if args and args[0] in groups:
                check_session(groups, args)
                continue
            if cli is None:
                with (root / registry_cli.CLI_TOML_REL).open("rb") as source:
                    cli = tomllib.load(source)
            if not check_invocation(cli, args):
                checked = False
    return checked
