; SPDX-License-Identifier: MIT
; quad_ids: the four quad-group inputs of a compute kernel, the LLVM IR a Metal
; compiler emits for:
;
;     kernel void quad_ids(device uint4 *out [[buffer(0)]],
;                          uint gid [[thread_position_in_grid]],
;                          ushort lane [[thread_index_in_quadgroup]],
;                          ushort quad [[quadgroup_index_in_threadgroup]],
;                          ushort width [[threads_per_quadgroup]],
;                          ushort quads [[quadgroups_per_threadgroup]])
;     {
;       out[gid] = uint4(lane, quad, width, quads);
;     }
;
; bifrost-check.sh requires it to translate and compile for Bifrost v6, and
; reads the NIR for the lowering of each input. Hand-written, MIT.

source_filename = "quad_ids"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

define void @quad_ids(ptr addrspace(1) %out, i32 %gid, i16 %lane, i16 %quad, i16 %width, i16 %quads) local_unnamed_addr {
  %l = zext i16 %lane to i32
  %q = zext i16 %quad to i32
  %w = zext i16 %width to i32
  %n = zext i16 %quads to i32
  %v0 = insertelement <4 x i32> undef, i32 %l, i64 0
  %v1 = insertelement <4 x i32> %v0, i32 %q, i64 1
  %v2 = insertelement <4 x i32> %v1, i32 %w, i64 2
  %v3 = insertelement <4 x i32> %v2, i32 %n, i64 3
  %t = zext i32 %gid to i64
  %po = getelementptr inbounds <4 x i32>, ptr addrspace(1) %out, i64 %t
  store <4 x i32> %v3, ptr addrspace(1) %po, align 16
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @quad_ids, !3, !4}
!3 = !{}
!4 = !{!5, !6, !7, !8, !9, !10}
!5 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"uint4", !"air.arg_name", !"out"}
!6 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"gid"}
!7 = !{i32 2, !"air.thread_index_in_quadgroup", !"air.arg_type_name", !"ushort", !"air.arg_name", !"lane"}
!8 = !{i32 3, !"air.quadgroup_index_in_threadgroup", !"air.arg_type_name", !"ushort", !"air.arg_name", !"quad"}
!9 = !{i32 4, !"air.threads_per_quadgroup", !"air.arg_type_name", !"ushort", !"air.arg_name", !"width"}
!10 = !{i32 5, !"air.quadgroups_per_threadgroup", !"air.arg_type_name", !"ushort", !"air.arg_name", !"quads"}
