; SPDX-License-Identifier: MIT
; fmed3_fs: Metal's median3(a, b, c) returns the middle of three ordered values.
; Tested on float (f16, f32) and integer (signed, unsigned) variants.
; bifrost-check.sh folds it with air2nir --eval and compiles it for Mali-G72.
; Hand-written, MIT.

source_filename = "fmed3_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

declare half @air.fmedian3.f16(half, half, half) local_unnamed_addr
declare float @air.fast_fmedian3.f32(float, float, float) local_unnamed_addr
declare i32 @air.median3.s.i32(i32, i32, i32) local_unnamed_addr
declare i32 @air.median3.u.i32(i32, i32, i32) local_unnamed_addr

define <{ <4 x i32> }> @fmed3_fs() local_unnamed_addr {
  %h = call fast half @air.fmedian3.f16(half 3.0, half -1.0, half 1.5)
  %hi = fptosi half %h to i32
  %f = call fast float @air.fast_fmedian3.f32(float 10.0, float 42.0, float 7.0)
  %fi = fptosi float %f to i32
  %s = call i32 @air.median3.s.i32(i32 -50, i32 20, i32 -10)
  %u = call i32 @air.median3.u.i32(i32 3000000000, i32 100, i32 500000)
  %v0 = insertelement <4 x i32> undef, i32 %hi, i64 0
  %v1 = insertelement <4 x i32> %v0, i32 %fi, i64 1
  %v2 = insertelement <4 x i32> %v1, i32 %s, i64 2
  %v3 = insertelement <4 x i32> %v2, i32 %u, i64 3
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
!3 = !{ptr @fmed3_fs, !4, !6}
!4 = !{!5}
!5 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"int4", !"air.arg_name", !"out"}
!6 = !{}
