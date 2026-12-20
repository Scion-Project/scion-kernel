; SPDX-License-Identifier: MIT
; vec6_insert_cs: a vector NIR has no value for. LLVM's SLP vectorizer turns
; six neighbouring float stores into one <6 x float> (iOS 27.3's MLX Winograd
; kernels, issue #869); Metal itself has no such type. nir_vector_insert on
; one asserted in nir_op_vec ("bad component count") and killed the host
; compiler with the whole library. The frontend must refuse the kernel by
; name instead (vector_nir_can_hold in air_to_nir.c): bifrost-check.sh wants
; REFUSED, never ASSERT. Shaped like:
;
;     kernel void vec6_insert_cs(device float *out [[buffer(0)]],
;                                uint gid [[thread_position_in_grid]])
;     {
;       for (int i = 0; i < 6; i++) out[gid * 6 + i] = i == 2 ? float(gid) : 0.0f;
;     }
;
; Hand-written, MIT.

source_filename = "vec6_insert_cs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

define void @vec6_insert_cs(ptr addrspace(1) %out, i32 %gid) local_unnamed_addr {
  %f = uitofp i32 %gid to float
  %v = insertelement <6 x float> zeroinitializer, float %f, i64 2
  %t = zext i32 %gid to i64
  %po = getelementptr inbounds <6 x float>, ptr addrspace(1) %out, i64 %t
  store <6 x float> %v, ptr addrspace(1) %po, align 4
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @vec6_insert_cs, !3, !4}
!3 = !{}
!4 = !{!5, !6}
!5 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"out"}
!6 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"gid"}
