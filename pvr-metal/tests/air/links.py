#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""A vertex and a fragment function in AIR for pvr-driver-test.sh with a value of its own for each of many outputs, as the shaders of
Mercury's posters have them (54 of them; a shader rarely has ten).
usage: pvr-metal/tests/air/links.py TO        (TO/pvr_links_vs.ll, pvr_links_fs.ll)"""
import sys

from make import HEAD

SMOOTH, FLAT, LINEAR = "!\"air.center\", !\"air.perspective\"", "!\"air.flat\"", "!\"air.center\", !\"air.no_perspective\""
# the words of each output and how it is interpolated (driver_test_links.c has the same)
LINKS = [(1, SMOOTH)] * 40 + [(1, FLAT)] * 5 + [(1, LINEAR)] * 5 + [(4, SMOOTH), (2, SMOOTH), (3, SMOOTH), (1, FLAT)]
FOOT = '''
!air.version = !{!0}
!air.language_version = !{!1}
!air.%s = !{!2}
!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @%s, !3, !4}
!3 = !{%s}
!4 = !{%s}
'''


def kind(words):
    return "float" if words == 1 else "<%d x float>" % words


def name(i, words):
    """how Apple's compiler names a value both functions know: the length of its name, the name, its type"""
    own = "l%d" % i
    return '!"generated(%d%s%s)", ' % (len(own), own, "f" if words == 1 else "Dv%d_f" % words)


def told(i, words):
    return '!"air.arg_type_name", !"%s", !"air.arg_name", !"l%d"' % ("float" if words == 1 else "float%d" % words, i)


def notes(first, texts):
    return ", ".join("!%d" % (first + i) for i in range(len(texts))), "\n".join("!%d = !{%s}" % (first + i, t) for i, t in enumerate(texts)) + "\n"


def vertex():
    """a triangle over the whole of the target whose corners are not equally far away; word k is 8 (k + 1) + (5 k + 3 corner) % 8"""
    lines, word = [], 0
    result = "<{ <4 x float>, %s }>" % ", ".join(kind(n) for n, _ in LINKS)
    last = "undef"

    def do(text):
        lines.append("  %%v%d = %s" % (len(lines), text))
        return "%%v%d" % (len(lines) - 1)
    at = do("getelementptr inbounds [3 x <4 x float>], ptr addrspace(2) @corners, i64 0, i64 %s" % do("zext i32 %corner to i64"))
    last = do("insertvalue %s undef, <4 x float> %s, 0" % (result, do("load <4 x float>, ptr addrspace(2) %s, align 16" % at)))
    three = do("mul i32 %corner, 3")
    for i, (words, _) in enumerate(LINKS):
        value = "undef"
        for k in range(words):
            own = do("uitofp i32 %s to float" % do("add i32 %s, %d" % (do("and i32 %s, 7" % do("add i32 %s, %d" % (three, 5 * word))), 8 * (word + 1))))
            value = own if words == 1 else do("insertelement %s %s, float %s, i32 %d" % (kind(words), value, own, k))
            word += 1
        last = do("insertvalue %s %s, %s %s, %d" % (result, last, kind(words), value, i + 1))
    given, texts = notes(10, ['!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"p"'] +
                         ['!"air.vertex_output", %s%s' % (name(i, n), told(i, n)) for i, (n, _) in enumerate(LINKS)])
    corners = ", ".join("<4 x float> <float %s, float %s, float %s, float %s>" % (x * w, y * w, 0.5 * w, w) for x, y, w in
                        [(-1.0, -1.0, 1.0), (3.0, -1.0, 2.0), (-1.0, 3.0, 4.0)])
    return (HEAD % "pvr_links_vs" + "@corners = internal addrspace(2) constant [3 x <4 x float>] [%s], align 16\n" % corners +
            "define %s @pvr_links_vs(i32 %%corner) local_unnamed_addr {\n" % result + "\n".join(lines) + "\n  ret %s %s\n}\n" % (result, last) +
            FOOT % ("vertex", "pvr_links_vs", given, "!9") + '!9 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"corner"}\n' + texts)


def fragment():
    """word k in column k of the target, and to each the number of the viewport is added: there is one, the first"""
    lines = ["  %x = extractelement <4 x float> %place, i32 0", "  %column = fptoui float %x to i32", "  %is0 = uitofp i32 %viewport to float"]
    word = 0
    for i, (words, _) in enumerate(LINKS):
        for k in range(words):
            own = "%%l%d" % i
            if words != 1:
                own = "%%w%d" % word
                lines.append("  %s = extractelement %s %%l%d, i32 %d" % (own, kind(words), i, k))
            lines.append("  %%c%d = icmp eq i32 %%column, %d\n  %%is%d = select i1 %%c%d, float %s, float %%is%d" % (word, word, word + 1, word, own, word))
            word += 1
    lines += ["  %%all = fadd float %%is0, %%is%d" % word,
              "  %out = insertelement <4 x float> <float 0.0, float 0.0, float 0.0, float 1.0>, float %all, i32 0", "  ret <4 x float> %out"]
    taken, texts = notes(10, ['i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"place"'] +
                         ['i32 %d, !"air.fragment_input", %s%s, %s' % (i + 1, name(i, n), how, told(i, n)) for i, (n, how) in enumerate(LINKS)] +
                         ['i32 %d, !"air.viewport_array_index", !"air.arg_type_name", !"uint", !"air.arg_name", !"viewport"' % (len(LINKS) + 1)])
    return (HEAD % "pvr_links_fs" + "define <4 x float> @pvr_links_fs(<4 x float> %%place, %s, i32 %%viewport) local_unnamed_addr {\n" %
            ", ".join("%s %%l%d" % (kind(n), i) for i, (n, _) in enumerate(LINKS)) + "\n".join(lines) + "\n}\n" +
            FOOT % ("fragment", "pvr_links_fs", "!9", taken) + '!9 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}\n' + texts)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    for file, text in ("pvr_links_vs", vertex()), ("pvr_links_fs", fragment()):
        with open("%s/%s.ll" % (sys.argv[1], file), "w") as f:
            f.write(text)
