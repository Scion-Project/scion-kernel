; SPDX-License-Identifier: MIT
; absdiff_fs: Metal's abs_diff is |x - y| without modulo overflow. Where the
; difference of two signed operands does not fit their type the answer is the
; full distance read as unsigned: char 100 and -100 give 200 (iabs of the
; wrapped difference gave 56), INT_MAX and INT_MIN give 0xffffffff (not 1),
; short 30000 and -30000 give 60000 (not 5536). bifrost-check.sh folds it with
; air2nir --eval. Hand-written, MIT.

source_filename = "absdiff_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

declare i32 @air.abs_diff.s.i32(i32, i32) local_unnamed_addr
declare i32 @air.abs_diff.u.i32(i32, i32) local_unnamed_addr
declare i16 @air.abs_diff.s.i16(i16, i16) local_unnamed_addr
declare i8 @air.abs_diff.s.i8(i8, i8) local_unnamed_addr

define <{ <4 x i32> }> @absdiff_fs() local_unnamed_addr {
  %a = call i32 @air.abs_diff.s.i32(i32 2147483647, i32 -2147483648)
  %b8 = call i8 @air.abs_diff.s.i8(i8 100, i8 -100)
  %b = zext i8 %b8 to i32
  %c = call i32 @air.abs_diff.u.i32(i32 1, i32 -1)
  %h = call i16 @air.abs_diff.s.i16(i16 30000, i16 -30000)
  %hz = zext i16 %h to i32
  %v0 = insertelement <4 x i32> undef, i32 %a, i64 0
  %v1 = insertelement <4 x i32> %v0, i32 %b, i64 1
  %v2 = insertelement <4 x i32> %v1, i32 %c, i64 2
  %v3 = insertelement <4 x i32> %v2, i32 %hz, i64 3
  %r = insertvalue <{ <4 x i32> }> undef, <4 x i32> %v3, 0
  ret <{ <4 x i32> }> %r
}

!llvm.module.flags = !{!0}
!air.version = !{!1}
!air.language_version = !{!2}
!air.fragment = !{!3}

!0 = !{i32 1, !"wchar_size", i32 4}
!1 = !{i32 2, i32 5, i32 0}
!2 = !{!"Metal", i32 3, i32 0, i32 0}
!3 = !{ptr @absdiff_fs, !4, !6}
!4 = !{!5}
!5 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"uint4", !"air.arg_name", !"out"}
!6 = !{}
