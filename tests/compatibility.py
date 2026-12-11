#!/usr/bin/env python3
"""Bash differential tests; Python is needed only for testing."""
import argparse
import collections
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import tempfile

CASES = []


def cases(group, entries, category="pass", reason=""):
    for name, script in entries.items():
        CASES.append(dict(group=group, name=name, script=script,
                          category=category, reason=reason))


cases("grammar", {
    "simple": "echo hello; printf '%s:%d\\n' world 42",
    "chains": "false && echo no; true || echo no; false || echo yes; true && echo ok",
    "left-associative": "true || false && echo yes; false && true || echo yes",
    "newlines": "echo a\n\n# comment\necho b\n",
    "continuations": "printf '%s\\n' a\\\nb; true &&\necho yes",
    "comments": "echo a#b '#x' \\#y; # tail\necho end",
    "if": "if false; then echo no; elif true; then echo yes; else echo no; fi",
    "nested-if": "if true; then if false; then :; else echo nested; fi; fi",
    "for": "for x in 'a b' c; do printf '<%s>\\n' \"$x\"; done",
    "for-positional": "set -- 'a b' c; for x; do echo \"$x\"; done",
    "while": "x=0; while [ \"$x\" -lt 3 ]; do echo \"$x\"; x=$((x+1)); done",
    "until": "x=0; until [ \"$x\" -eq 2 ]; do echo \"$x\"; x=$((x+1)); done",
    "case": "x=abc; case $x in z*) echo no;; a*|b*) echo yes;; esac",
    "case-quoted": "x=abc; p='a*'; case $x in \"abc\") echo yes;; esac; case $x in $p) echo pattern;; esac",
    "case-retest": "case abc in a*) echo a;;& b*) echo no;; a*) echo again;; *) echo no;; esac",
    "case-fallthrough": "case a in a) echo a;& b) echo b;; *) echo no;; esac",
    "group": "x=1; { x=2; echo group; }; echo $x",
    "subshell": "x=1; (x=2; cd /; echo $x); echo $x",
    "negation": "! false; echo $?; ! true; echo $?",
    "empty-input": "# nothing\n",
})
cases("syntax", {
    "trailing-pipe": "echo bad |", "trailing-and": "echo bad &&",
    "double-pipe": "echo bad | | cat", "double-semi": "echo bad ;; echo no",
    "missing-then": "if true; fi", "missing-fi": "if true; then echo no",
    "quote": "echo 'unclosed", "substitution": "echo $(echo no",
    "redirection": "echo no >", "empty-condition": "if; then :; fi",
    "empty-body": "while true; do; done", "missing-separator": "{ echo no }",
    "function-body": "f() { if true; }; echo no",
}, "expected difference", "Diagnostic wording may differ; status, output, files and presence of stderr must agree")
cases("expansion", {
    "quotes": "x='a b'; printf '<%s>\\n' '$x' \"$x\" a\"b c\"d \"a'c\"",
    "escaping": "printf '<%s>\\n' a\\ b \\$HOME \"a\\qb\" \\*",
    "ansi-quotes": "printf '<%s>\\n' $'a\\tb' $'it\\'s' $'\\x41\\101'",
    "locale-quotes": "printf '<%s>\\n' $\"a b\"",
    "empty": "unset x; printf '<%s>\\n' \"$x\" $x a\"\"",
    "splitting": "x=' a  b '; printf '<%s>\\n' $x \"$x\"",
    "ifs": "IFS=:; x='a::b:'; printf '<%s>\\n' $x",
    "ifs-empty": "IFS=; x='a b'; printf '<%s>\\n' $x",
    "special": "false; echo $?; echo $$ | grep -Eq '^[0-9]+$'; echo $?",
    "default": "unset x; echo \"${x:-fallback}:${x+set}\"; x=; echo \"${x-default}:${x:-default}\"",
    "alternate": "x=abc; echo \"${x:+yes}:${x+yes}:${missing+no}\"",
    "assignment": "unset x; echo \"${x:=value}:$x\"; echo $x",
    "lazy-default": "x=yes; echo \"${x:-$(echo wrong > side)}\"; echo \"${missing:+$(echo wrong > other)}\"",
    "nested-default": "unset x y; echo \"${x:-${y:-deep}}\"",
    "length": "x=abcdef; echo ${#x}",
    "trim": "x=abcabc; echo ${x#a*c}:${x##a*c}:${x%a*c}:${x%%a*c}",
    "replace": "x=banana; echo ${x/a/o}:${x//a/o}",
    "substring": "x=abcdef; echo ${x:2:3}:${x: -2}",
    "positional": "set -- 'a b' '' c; printf '<%s>\\n' \"$@\"; echo $#; shift; printf '<%s>\\n' \"$@\"",
    "positional-zero": "set -- a b; echo $0; shift; echo $0; set --; echo $0",
    "positional-star": "set -- a b c; IFS=:; echo \"$*\"",
    "positional-concat": "set -- 'a b' '' c; printf '<%s>\\n' pre\"$@\"post",
    "empty-at": "set --; printf '<%s>\\n' start \"$@\" end",
    "brace": "printf '<%s>\\n' {a,b}c {1..3} {c..a}",
    "brace-nested": "printf '<%s>\\n' {a,{b,c}}x",
    "brace-quotes": "printf '<%s>\\n' \"p\"{a,b} '{a,b}' \\{a,b\\}",
    "tilde": "test ~ = \"$HOME\"; echo $?; x=~/a; echo \"$x\"; echo '~'",
    "globbing": "touch a.txt b.txt .hidden; printf '<%s>\\n' *.txt missing*",
    "mixed-glob": "mkdir d; touch d/a.txt d/b.txt; printf '<%s>\\n' \"d/\"*.txt",
    "escaped-glob": "touch a.txt; printf '<%s>\\n' \\*.txt \"*.txt\"",
})
cases("substitution", {
    "basic": "x=$(printf 'a\\nb\\n\\n'); printf '<%s>\\n' \"$x\"",
    "nested": "echo \"$(echo \"$(printf '%s' inner)\")\"",
    "backticks": "echo `printf '%s' old`; x=`false`; echo $?",
    "status": "false; echo \"$(true):$?\"; x=$(false); echo $?",
    "multiple-status": "x=$(false) y=ok; echo $?; x=$(true) y=$(false); echo $?",
    "isolation": "x=outer; echo \"$(x=inner; echo $x)\"; echo $x",
    "multiline": "echo \"$(x=yes\necho $x)\"",
})
cases("arithmetic", {
    "precedence": "echo $((1+2*3)) $(((2+3)*4)) $((9/2)) $((9%2))",
    "variables": "x=7; echo $((x+2)); echo $((x=3)); echo $x",
    "compound": "x=4; echo $((x+=3)); echo $x",
    "logical": "echo $((1<2 && 3!=4)) $((1<<4)) $((2**8))",
    "short-circuit": "x=0; echo $((0 && (x=1))) $x; echo $((1 || (x=2))) $x; echo $((1 ? 7 : 1/0))",
    "bases": "echo $((010)) $((0xff))",
    "wrap": "echo $((9223372036854775807+1)) $((1<<65))",
})
cases("environment", {
    "private": "unset PRIVATE; PRIVATE=hidden; sh -c 'echo \"${PRIVATE-unset}\"'; echo $PRIVATE",
    "export": "unset X; X=one; export X; sh -c 'echo \"$X\"'; X=two; sh -c 'echo \"$X\"'; unset X; sh -c 'echo \"${X-unset}\"'",
    "export-unset": "unset X; export X; echo \"${X-unset}\"; X=yes; sh -c 'echo \"$X\"'",
    "unexport": "export X=yes; export -n X; sh -c 'echo \"${X-unset}\"'; echo $X",
    "prefix": "unset X; X=temp sh -c 'echo \"$X\"'; echo \"${X-unset}\"",
    "builtin-prefix": "X=old; X=temp eval 'echo $X'; echo $X; sh -c 'echo \"${X-unset}\"'",
    "assignment-order": "unset A B; A=one B=$A; echo \"$A:$B\"",
    "prefix-argument": "X=old; X=new printf '%s\\n' \"$X\"; echo $X",
    "local": "x=outer; f() { local x=inner; echo $x; }; f; echo $x; sh -c 'echo \"${x-unset}\"'",
    "local-export": "export X=outer; f() { local X=inner; sh -c 'echo \"$X\"'; }; f; sh -c 'echo \"$X\"'",
    "path-empty": "printf '#!/bin/sh\\necho local\\n' > tool; chmod +x tool; PATH=; command -v tool; tool",
    "path-trailing": "printf '#!/bin/sh\\necho local\\n' > tool; chmod +x tool; PATH=/nonexistent:; command -v tool; tool",
})
cases("pipeline", {
    "basic": "printf 'a\\nb\\n' | tr a-z A-Z | cat",
    "status": "false | true; echo $?; true | false; echo $?",
    "pipefail": "set -o pipefail; false | true; echo $?; sh -c 'exit 3' | sh -c 'exit 7' | true; echo $?",
    "compound-isolation": "x=outer; echo inner | { read x; echo $x; }; echo $x",
    "compound-left": "{ echo a; echo b; } | tr a-z A-Z",
    "compound-both": "{ echo a; } | { read x; echo \"got:$x\"; }",
    "loop": "printf 'a\\nb\\n' | while read x; do echo \"L:$x\"; done; echo \"${x-unset}\"",
    "function": "f() { echo \"function:$1\"; }; f yes | cat",
    "function-right": "f() { read x; echo \"function:$x\"; }; echo yes | f",
    "expansion-isolation": "unset x; echo \"${x:=inside}\" | cat; echo \"${x-unset}\"",
    "buffer-before-fork": "printf before; echo after | cat",
    "sigpipe": "yes | head -n 1; echo $?",
    "compound-early-exit": "yes | { :; }; echo done",
    "subshell-stage": "echo yes | (read x; echo $x)",
})
cases("redirection", {
    "files": "echo one > file; echo two >> file; cat < file",
    "ordering": "sh -c 'echo out; echo err >&2' > file 2>&1; cat file",
    "ordering-reversed": "sh -c 'echo out; echo err >&2' 2>&1 > file; cat file",
    "builtin-buffer": "printf before; echo inside > file; echo after; cat file",
    "stderr": "echo err >&2; echo out",
    "both": "sh -c 'echo out; echo err >&2' &> file; cat file",
    "group": "{ echo a; echo b; } > file; cat file",
    "loop": "for x in a b; do echo $x; done > file; cat file",
    "here-string": "x='a b'; cat <<< \"$x\"",
    "heredoc": "x=hello\ncat <<EOF\n$x world\nEOF\necho after",
    "heredoc-quoted": "cat <<'EOF'\n$HOME $(echo no)\nEOF\n",
    "heredoc-tabs": "cat <<-EOF\n\talpha\n\tEOF\n",
    "heredoc-lazy": "false && cat <<EOF\n$(echo bad > side)\nEOF\necho done",
    "heredoc-order": "x=before; x=after; cat <<EOF\n$x\nEOF\n",
    "heredoc-multiple": "cat <<A <<B\nfirst\nA\nsecond\nB\n",
})
cases("control", {
    "break": "for x in a b c; do echo $x; break; echo no; done; echo end",
    "continue": "for x in a b; do echo $x; continue; echo no; done; echo end",
    "nested-break": "for x in a b; do for y in c d; do echo $x$y; break 2; done; echo no; done; echo end",
    "nested-continue": "for x in a b; do for y in c d; do echo $x$y; continue 2; done; echo no; done; echo end",
    "return": "f() { echo before; return 7; echo no; }; f; echo $?; echo after",
    "function-params": "set -- outer; f() { echo \"$1:$#\"; set -- inner; }; f 'a b'; echo \"$1:$#\"",
    "recursive": "f() { if [ $1 -gt 0 ]; then f $(($1-1)); else echo done; fi; }; f 5",
    "source": "printf 'X=sourced\\necho sourced\\nreturn 5\\necho no\\n' > sourced; . ./sourced; echo \"$?:$X\"",
    "source-params": "set -- outer; printf 'echo \"$1:$#\"\\n' > sourced; . ./sourced a b; echo \"$1:$#\"",
    "eval": "x=ok; eval 'echo $x'",
    "exit-trap": "trap 'echo trap:$?' EXIT; false",
    "exit-trap-exit": "trap 'exit 9' EXIT; exit 3",
    "errexit": "set -e; false; echo no",
    "errexit-and": "set -e; false && echo no; echo yes",
    "errexit-negate": "set -e; ! true; echo yes",
    "errexit-condition": "set -e; if false; then echo no; fi; echo yes",
    "errexit-function": "set -e; f() { false; echo yes; }; f && echo end",
    "dbracket": "[[ abc == a* && -n x ]] && echo yes; [[ a < b ]] && echo sorted",
    "dbracket-no-side-effects": "false && [[ $(echo bad > side) == x ]]; echo done",
    "dbracket-once": "[[ $(echo x >> side; echo yes) == yes ]]; cat side",
    "dbracket-short-circuit": "[[ yes == yes || $(echo bad > side) == x ]]; echo done",
    "wait": "sh -c 'exit 7' & p=$!; test -n \"$p\"; echo $?; wait \"$p\"; echo $?",
    "wait-all": "sh -c 'exit 7' & wait; echo $?",
    "background-chain": "false && echo no & wait; echo end",
    "background-compound": "x=outer; { x=inner; echo $x; } & wait; echo $x",
})
cases("builtins", {
    "read": "printf ' a b  c  \\n' > input; read x y < input; printf '<%s><%s>\\n' \"$x\" \"$y\"",
    "read-escapes": "printf '%s\\n' 'a\\tb' > input; read x < input; echo \"$x\"",
    "read-eof": "printf partial > input; read x < input; echo \"$?:$x\"",
    "read-raw": "printf '%s\\n' 'a\\tb' > input; read -r x < input; echo \"$x\"",
    "shift-overflow": "set -- a; shift 2; echo \"$?:$#:$1\"",
    "printf": "printf '%04d:%s:%%\\n' 3 yes; printf '%s,' a b c",
    "printf-empty-quote": "printf '%q\\n' ''",
    "command-function": "f() { :; }; command -v f",
    "cd": "mkdir d; cd d; pwd; cd ..; pwd",
})
cases("aliases", {"expansion": "alias hi='echo hello'\nhi\n"})
cases("regression", {
    "compound-external": "{ /bin/true; echo yes; } | cat",
    "function-external": "f() { /bin/true; echo yes; }; f | cat",
    "background-external": "/bin/true && echo yes & wait",
    "command-subst-external": "echo \"$(/bin/true; echo yes)\" | cat",
    "self-redefine": "f() { f() { echo new; }; echo old; }; f; f",
    "self-unset": "f() { unset -f f; echo yes; }; f",
    "function-alias": "alias hi='echo yes'\nf() { hi; }\nf; f",
    "read-repeated": "printf 'a\\nb\\n' > input; { read a; read b; } < input; echo $a:$b",
    "read-redirections": "echo a > a; echo b > b; read x < a; read y < b; echo $x:$y",
    "loop-redirect": "x=0; while [ $x -lt 2 ]; do echo $x; x=$((x+1)); done > out; cat out",
    "heredoc-in-loop": "for x in a b; do\ncat <<EOF\n$x\nEOF\ndone\n",
    "heredoc-in-function": "f() {\ncat <<EOF\n$1\nEOF\n}\nf yes\nf again\n",
    "heredoc-escaped-delimiter": "cat <<E\\OF\n$HOME\nEOF\n",
    "heredoc-partial-quote": "cat <<E'OF'\n$HOME\nEOF\n",
    "arithmetic-recursive-var": "x='2+3'; echo $((x*2))",
    "arithmetic-inc": "x=0; echo $((x++)) $((++x)) $x",
    "arithmetic-comma": "echo $((x=1, x+=2, x)) $x",
    "arithmetic-div-overflow": "echo $((-9223372036854775807-1)) $(((-9223372036854775807-1)/-1))",
    "assignment-empty-cmdsub": "x=$(false); echo $?; y=ok; echo $?",
    "private-path": "printf '#!/bin/sh\\necho found\\n' > tool; chmod +x tool; unset PATH; PATH=.; tool",
    "assignment-quoted": "export X='a b'; echo \"$X\"; sh -c 'echo \"$X\"'",
    "status-in-prefix": "false; X=$? printf '%s\\n' \"$?\"; echo $?",
    "local-unset": "export X=old; f() { local X=new; unset X; }; f; sh -c 'echo $X'",
})
cases("aliases", {"same-line": "alias hi='echo hello'; hi"}, "expected difference",
      "Voish retains immediate same-line alias expansion")
cases("unsupported", {
    "arrays": "a=(one two); echo ${a[1]}",
    "process-substitution": "cat <(echo yes)",
    "fd-redirection": "exec 3>file; echo yes >&3; exec 3>&-; cat file",
    "signal-traps": "trap 'echo caught' USR1; kill -USR1 $$; echo after",
    "arithmetic-command": "x=0; ((x++)); echo $x",
    "c-for": "for ((i=0;i<2;i++)); do echo $i; done",
}, "unsupported", "Not implemented natively")
cases("errors", {
    "nounset": "set -u; echo $MISSING; echo no",
    "nounset-braced": "set -u; echo ${MISSING}; echo no",
    "division": "echo $((1/0)); echo no",
    "bad-expansion": "echo ${x!}; echo no",
    "missing-file": "cat < missing; echo $?; echo yes",
    "missing-compound-file": "{ echo no; } < missing; echo $?; echo yes",
    "command-not-found": "missing_command; echo $?",
    "not-executable": "echo yes > tool; ./tool; echo $?",
    "exec-missing": "exec missing_command; echo no",
}, "expected difference", "Diagnostic wording differs; other effects must match")
cases("nested", {
    "group-pipe": "{ echo yes | cat; echo after; } | cat",
    "if-pipe": "if true; then echo yes | cat; fi",
    "loop-pipe": "for x in a b; do echo $x | cat; done",
    "function-pipe": "f() { echo yes | cat; }; f",
    "special-braces": "set -- one two; false; echo ${?}:${#}:${1}:${2}",
    "lazy-error": "x=yes; echo ${x:?bad}; echo ${missing+${other:?bad}}",
    "persistent-exec": "exec > out; echo yes; echo after",
    "compound-heredoc": "for x in a b; do\ncat <<EOF\n} fi done \" $x\nEOF\ndone\necho after\n",
})
for mode in ("script", "stdin"):
    for name, script in {
        "multiline": "x=one\necho $x\nfor x in a b; do\necho $x\ndone\n",
        "heredoc": "x=yes\ncat <<EOF\n$x\nEOF\necho after\n",
        "ansi": "printf '%s\\n' $'it\\'s'\necho after\n",
        "syntax-later": "echo before\necho ;;\necho after\n",
        "positional": "echo $0\nset -- a b\necho $0:$1:$#\n",
    }.items():
        CASES.append(dict(group=mode, name=name, script=script, mode=mode,
                          category="expected difference" if name == "syntax-later" else "pass",
                          reason="Diagnostic wording differs" if name == "syntax-later" else ""))
CASES.append(dict(group="stdin", name="read-owns-next-line", mode="stdin",
                  script="read x\nhello world\necho \"$x\"\n", category="pass", reason=""))
for filename in ("heredoc-regression.voish", "heredoc-multiline.voish", "batch-heredoc.voish",
                 "heredoc-expand.voish", "heredoc-dash.voish"):
    # Preserve old scripts but redirect their historical absolute temp paths
    # into each shell's own isolated working directory.
    script = (Path(__file__).parent / filename).read_text().replace("/tmp/voish-", "./voish-")
    CASES.append(dict(group="legacy-heredoc", name=filename, mode="script",
                      script=script, category="pass", reason=""))
for filename in ("batch-regression.voish", "probe.voish"):
    CASES.append(dict(group="legacy", name=filename, mode="script",
                      script=(Path(__file__).parent / filename).read_text(),
                      category="pass", reason=""))


def snapshot(root):
    result = {}
    for p in sorted(root.rglob("*")):
        rel = p.relative_to(root).as_posix()
        if rel == "script":
            continue
        if p.is_symlink():
            result[rel] = ["symlink", os.readlink(p)]
        elif p.is_file():
            result[rel] = ["file", p.read_bytes().hex(), p.stat().st_mode & 0o777]
        elif p.is_dir():
            result[rel] = ["directory"]
    return result


def run(shell, item, root, bash):
    root.mkdir(exist_ok=True)
    (root / "home").mkdir()
    env = {"PATH": "/usr/bin:/bin", "HOME": str(root / "home"), "LC_ALL": "C",
           "USER": "voish-test", "TERM": "dumb", "PWD": str(root),
           "XDG_CONFIG_HOME": str(root / "home" / ".config")}
    prefix = [shell] + (["--noprofile", "--norc", "-O", "expand_aliases"] if bash else [])
    mode = item.get("mode", "command")
    data = None
    if mode == "script":
        (root / "script").write_text(item["script"])
        cmd = prefix + ["script"]
    elif mode == "stdin":
        cmd = prefix
        data = item["script"].encode()
    else:
        cmd = prefix + ["-c", item["script"], "compatibility"]
    if item["group"] == "legacy":
        # ls -la in the original batch script observes fixture metadata too.
        for fixture in (root / "home", root / "script", root, root.parent):
            os.utime(fixture, (946684800, 946684800))
    proc = subprocess.Popen(cmd, cwd=root, env=env,
                            stdin=subprocess.PIPE if data is not None else subprocess.DEVNULL, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, start_new_session=True)
    timeout = False
    try:
        out, err = proc.communicate(data, timeout=5)
    except subprocess.TimeoutExpired:
        timeout = True
        os.killpg(proc.pid, signal.SIGKILL)
        out, err = proc.communicate()
    try:
        os.killpg(proc.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    def normalize(data):
        text = data.decode("utf-8", "backslashreplace").replace(str(root), "<TMP>")
        return text.replace(shell, "<SHELL>") if mode == "stdin" else text
    return dict(stdout=normalize(out), stderr=normalize(err), status=proc.returncode,
                files=snapshot(root), timeout=timeout)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--voish", default=str(Path(__file__).resolve().parents[1] / "voish"))
    ap.add_argument("--group", action="append")
    ap.add_argument("--json")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()
    bash = shutil.which("bash")
    if not bash:
        ap.error("bash is required as behavioral reference")
    results = []
    with tempfile.TemporaryDirectory(prefix="voish-compat-", dir="/tmp/opencode" if Path("/tmp/opencode").is_dir() else None) as td:
        for index, item in enumerate(CASES):
            if args.group and item["group"] not in args.group:
                continue
            bash_root, voish_root = Path(td) / f"{index}-bash", Path(td) / f"{index}-voish"
            bash_root.mkdir()
            voish_root.mkdir()
            a = run(bash, item, bash_root, True)
            b = run(str(Path(args.voish).resolve()), item, voish_root, False)
            category = item["category"]
            if category == "unsupported":
                status = "unsupported"
            elif a == b:
                status = "pass"
            elif category == "expected difference":
                allowed = (item["name"] == "same-line" and item["group"] == "aliases" and
                           a["stdout"] == "" and a["status"] == 127 and bool(a["stderr"]) and
                           b["stdout"] == "hello\n" and b["status"] == 0 and not b["stderr"] and
                           a["files"] == b["files"] and not a["timeout"] and not b["timeout"])
                semantic = all(a[k] == b[k] for k in ("stdout", "status", "files", "timeout"))
                status = "expected difference" if allowed or (semantic and bool(a["stderr"]) == bool(b["stderr"])) else "fail"
            else:
                status = "fail"
            known_signal = item["group"] == "unsupported" and item["name"] == "signal-traps" and b["status"] == -signal.SIGUSR1
            if b["timeout"] or (b["status"] < 0 and not known_signal):
                status = "fail"
            results.append(dict(group=item["group"], name=item["name"], result=status,
                                reason=item["reason"], bash=a, voish=b))
            if args.verbose or status == "fail":
                print(f"{status.upper():20} {item['group']}/{item['name']}")
                if status == "fail":
                    for key in a:
                        if a[key] != b[key]:
                            print(f"  {key}: bash={str(a[key])[:350]!r} voish={str(b[key])[:350]!r}")
    counts = collections.Counter(r["result"] for r in results)
    print(" ".join(f"{k}={counts[k]}" for k in ("pass", "fail", "unsupported", "expected difference")))
    if args.json:
        Path(args.json).write_text(json.dumps(dict(counts=dict(counts), cases=results), indent=2) + "\n")
    return bool(counts["fail"])


if __name__ == "__main__":
    raise SystemExit(main())
