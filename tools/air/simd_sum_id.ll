; simd_sum_id: simd_sum and simd_broadcast in a compute kernel, the LLVM IR
; a Metal compiler emits for:
;
;     kernel void simd_sum_id(device float *out [[buffer(0)]],
;                             uint gid [[thread_position_in_grid]])
;     {
;       float s = simd_sum(float(gid));
;       float b = simd_broadcast(s, 0);
;       out[gid] = b;
;     }
;
; Exercises Mesa's nir_intrinsic_reduce -> nir_intrinsic_read_invocation
; lowering on Bifrost v6 (Mali-G72, BIFROST_LIMITED_CLPER). Hand-written, MIT.

source_filename = "simd_sum_id"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

declare float @air.simd_sum.f32(float)
declare float @air.simd_broadcast.f32(float, i32)

define void @simd_sum_id(ptr addrspace(1) %out, i32 %gid) local_unnamed_addr {
  %f = uitofp i32 %gid to float
  %s = call float @air.simd_sum.f32(float %f)
  %b = call float @air.simd_broadcast.f32(float %s, i32 0)
  %t = zext i32 %gid to i64
  %po = getelementptr inbounds float, ptr addrspace(1) %out, i64 %t
  store float %b, ptr addrspace(1) %po, align 4
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @simd_sum_id, !3, !4}
!3 = !{}
!4 = !{!5, !6}
!5 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"out"}
!6 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"gid"}
