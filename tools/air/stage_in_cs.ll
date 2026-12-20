; SPDX-License-Identifier: MIT
; stage_in_cs: a compute kernel with a [[stage_in]] parameter, fetched by the
; pipeline's stageInputDescriptor (SceneKit's blend_generic and others in
; iOS 27.3, issue #869). As a shader input it became load_input in a compute
; shader and Bifrost's compiler asserted ("Unsupported shader stage") with
; the whole library. The frontend must refuse it by name where it is read:
; bifrost-check.sh wants REFUSED, never ASSERT (stage_in_unused_cs.ll, which
; never reads it, must compile). Shaped like:
;
;     struct In { float4 v [[attribute(0)]]; };
;     kernel void stage_in_cs(In in [[stage_in]], device float4 *out [[buffer(1)]],
;                             uint gid [[thread_position_in_grid]])
;     {
;       out[gid] = in.v;
;     }
;
; Hand-written, MIT.

source_filename = "stage_in_cs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

define void @stage_in_cs(<4 x float> %v, ptr addrspace(1) %out, i32 %gid) local_unnamed_addr {
  %t = zext i32 %gid to i64
  %po = getelementptr inbounds <4 x float>, ptr addrspace(1) %out, i64 %t
  store <4 x float> %v, ptr addrspace(1) %po, align 16
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @stage_in_cs, !3, !4}
!3 = !{}
!4 = !{!5, !6, !7}
!5 = !{i32 0, !"air.stage_in", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"v"}
!6 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"out"}
!7 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"gid"}
