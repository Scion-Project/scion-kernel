; SPDX-License-Identifier: MIT
; clip_dist_vs: [[clip_distance]] vertex outputs in both array (6 planes across
; CLIP_DIST0 and CLIP_DIST1) and scalar float forms. Hand-written, MIT.

source_filename = "clip_dist_vs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

define <{ <4 x float>, [6 x float] }> @clip6_vs(<4 x float> %pos) local_unnamed_addr {
  %x = extractelement <4 x float> %pos, i32 0
  %y = extractelement <4 x float> %pos, i32 1
  %c0 = insertvalue [6 x float] undef, float %x, 0
  %c1 = insertvalue [6 x float] %c0, float %y, 1
  %c2 = insertvalue [6 x float] %c1, float 1.0, 2
  %c3 = insertvalue [6 x float] %c2, float 2.0, 3
  %c4 = insertvalue [6 x float] %c3, float %x, 4
  %c5 = insertvalue [6 x float] %c4, float 3.0, 5
  %r0 = insertvalue <{ <4 x float>, [6 x float] }> undef, <4 x float> %pos, 0
  %r1 = insertvalue <{ <4 x float>, [6 x float] }> %r0, [6 x float] %c5, 1
  ret <{ <4 x float>, [6 x float] }> %r1
}

define <{ <4 x float>, float }> @clip1_vs(<4 x float> %pos) local_unnamed_addr {
  %x = extractelement <4 x float> %pos, i32 0
  %r0 = insertvalue <{ <4 x float>, float }> undef, <4 x float> %pos, 0
  %r1 = insertvalue <{ <4 x float>, float }> %r0, float %x, 1
  ret <{ <4 x float>, float }> %r1
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.vertex = !{!2, !7}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @clip6_vs, !3, !6}
!3 = !{!4, !5}
!4 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!5 = !{!"air.clip_distance", !"air.arg_type_name", !"float", !"air.arg_name", !"clip"}
!6 = !{!10}
!7 = !{ptr @clip1_vs, !8, !6}
!8 = !{!4, !9}
!9 = !{!"air.clip_distance", !"air.arg_type_name", !"float", !"air.arg_name", !"d"}
!10 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
