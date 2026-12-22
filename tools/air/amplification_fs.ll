; SPDX-License-Identifier: MIT
; amplification_fs: [[amplification_id]] and [[amplification_count]], for a device whose
; maxVertexAmplificationCount is 1: the id is 0, the count 1. air2nir --eval prints its output. Hand-written, MIT.

source_filename = "amplification_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

define <{ <4 x i32> }> @amplification_fs(i32 %id, i16 %count) local_unnamed_addr {
  %c = zext i16 %count to i32
  %v0 = insertelement <4 x i32> <i32 undef, i32 undef, i32 11, i32 12>, i32 %id, i64 0
  %v1 = insertelement <4 x i32> %v0, i32 %c, i64 1
  %r = insertvalue <{ <4 x i32> }> undef, <4 x i32> %v1, 0
  ret <{ <4 x i32> }> %r
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.fragment = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @amplification_fs, !3, !5}
!3 = !{!4}
!4 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"uint4", !"air.arg_name", !"out"}
!5 = !{!6, !7}
!6 = !{i32 0, !"air.amplification_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"id"}
!7 = !{i32 1, !"air.amplification_count", !"air.arg_type_name", !"ushort", !"air.arg_name", !"count"}
