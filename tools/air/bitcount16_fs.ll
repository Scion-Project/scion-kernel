; SPDX-License-Identifier: MIT
; bitcount16_fs: Metal's ctz, clz and popcount on a ushort return a ushort.
; NIR's find_lsb, uclz and bit_count give 32 bits, and the 16-bit ctz (a
; select between the type's width and find_lsb) asserted in nir_builder on
; MPSMatrix's MatrixSoftMaxGradient (iOS 27.3, issue #869). bifrost-check.sh
; folds it with air2nir --eval: ctz(256) = 8, ctz(0) = 16, clz(1) = 15,
; popcount(0xffff) = 16. Hand-written, MIT.

source_filename = "bitcount16_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

declare i16 @air.ctz.i16(i16) local_unnamed_addr
declare i16 @air.clz.i16(i16) local_unnamed_addr
declare i16 @air.popcount.i16(i16) local_unnamed_addr

define <{ <4 x i32> }> @bitcount16_fs() local_unnamed_addr {
  %a = call i16 @air.ctz.i16(i16 256)
  %b = call i16 @air.ctz.i16(i16 0)
  %c = call i16 @air.clz.i16(i16 1)
  %d = call i16 @air.popcount.i16(i16 -1)
  %a32 = zext i16 %a to i32
  %b32 = zext i16 %b to i32
  %c32 = zext i16 %c to i32
  %d32 = zext i16 %d to i32
  %v0 = insertelement <4 x i32> undef, i32 %a32, i64 0
  %v1 = insertelement <4 x i32> %v0, i32 %b32, i64 1
  %v2 = insertelement <4 x i32> %v1, i32 %c32, i64 2
  %v3 = insertelement <4 x i32> %v2, i32 %d32, i64 3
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
!3 = !{ptr @bitcount16_fs, !4, !6}
!4 = !{!5}
!5 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"int4", !"air.arg_name", !"out"}
!6 = !{}
