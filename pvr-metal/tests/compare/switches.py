# SPDX-License-Identifier: MIT-0
"""Values for a function's row of switches (a function constant of four whole numbers, as RenderBox has it: every few bits choose
one of several ways to draw). A row that no program asks for ends in code the compiler was told is never reached, where any answer
is as good as another: nothing to compare. So rows are made up until LLVM sees that none of that is left."""
import random
import re
import subprocess

ROW = re.compile(r'^(@\S+MTL_FC_INIT_(\d+)_Dv4_j) = .* undef, section "air.fc_initializer".*$', re.M)
SAME = "declare i8 @air.normalize_function_constant_predicate.i8(i8)"
NEVER = "never_reached"
PASSES = "globalopt,inline,ipsccp,function(simplifycfg,instcombine,sccp,simplifycfg),globaldce"


def marked(text):
    """the module with its row left open, a call wherever nothing is ever to come, and for each argument that is only there with some
    rows a function that says whether it is; None: it has no row"""
    row = ROW.search(text)
    if row is None:
        return None
    text = text[:row.start()] + "%s = internal addrspace(2) constant <4 x i32> <ROW>" % row.group(1) + text[row.end():]
    text = re.sub(r"^" + re.escape(SAME) + r".*$", "define i8 @air.normalize_function_constant_predicate.i8(i8 %x) { ret i8 %x }", text, flags=re.M)
    text = re.sub(r"^  unreachable\b", "  call void @%s()\n  unreachable" % NEVER, text, flags=re.M)
    text = re.sub(r"^target triple = .*$", "", text, flags=re.M)      # opt knows no "air64"
    text = re.sub(r"^@llvm.compiler.used = .*$", "", text, flags=re.M)      # or a switch may be read by others and is not worked out
    switch = dict(re.findall(r"^(!\d+) = !{ptr addrspace\(2\) (@\S+), ", text, flags=re.M))
    for argument, by in re.findall(r'^!\d+ = !{i32 (\d+), !"air.function_constant", (!\d+), ', text, flags=re.M):
        text += "define i8 @there_%s() {\n  %%v = load i8, ptr addrspace(2) %s\n  ret i8 %%v\n}\n" % (argument, switch[by])
    return row.group(2), text + "declare void @%s() noreturn\n" % NEVER


def known(line):
    """whether LLVM knew all that a line works with: "undef" is anything, and "poison" what is not a number, among others"""
    return not re.search(r"\b(poison|undef)\b", line) or re.search(r" = (insertelement|insertvalue|shufflevector) ", line)


def whole(text, name, sure=True):
    """whether what LLVM made of the function has all it uses: no function of somebody else's library, no argument that is not there
    with this row, and, to be sure of any answer, no way that is never gone and nothing that is not known"""
    body = re.search(r'^define [^\n]*@"?%s"?\(.*?^}' % re.escape(name), text, flags=re.M | re.S)
    if body is None:
        return False
    here = set(re.findall(r'^define [^\n]*?@"?([\w.]+)', text, flags=re.M)) | (set() if sure else {NEVER})
    called = re.findall(r'call [^@\n]*@"?([\w.]+)', body.group(0))
    if any(not f.startswith(("air.", "llvm.")) and f not in here for f in called):
        return False
    if sure and not all(map(known, body.group(0).splitlines())):
        return False
    gone = re.findall(r"^define i8 @there_(\d+)\(\)[^\n]*\n(?:\w+:[^\n]*\n)?\s*ret i8 0$", text, flags=re.M)
    return not any(re.search(r"%%%s\b" % n, body.group(0).split("\n", 1)[1]) for n in gone)


def rows(text, name, wanted, tries, seed):
    """'INDEX=a,b,c,d' for each. A function that chooses by a buffer too (uber_fragment) keeps ways that are never gone with every
    row: then the rows that have only that against them, and three times as many, as each is one choice of the buffer's as well"""
    found, maybe, some = [], [], random.Random(seed)
    index, text = marked(text) or (None, None)
    while index is not None and len(found) < wanted and tries > 0:
        row = [some.getrandbits(32) & some.getrandbits(32) for _ in range(4)]
        made = subprocess.run(["opt", "-S", "-inline-threshold=100000", "-passes=" + PASSES, "-", "-o", "-"],
                              input=text.replace("<ROW>", "<%s>" % ", ".join("i32 %d" % v for v in row)).encode(), capture_output=True)
        text_made, said = made.stdout.decode(errors="replace"), "%s=%s" % (index, ",".join(map(str, row)))
        if whole(text_made, name):
            found.append(said)
        elif len(maybe) < 3 * wanted and whole(text_made, name, sure=False):
            maybe.append(said)
        tries -= 1
    return found or maybe
