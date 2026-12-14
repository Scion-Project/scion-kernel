; SPDX-License-Identifier: MIT
; sincos_fs: air.fast_sincos returns the sine and writes the cosine through a
; pointer to a local, as Mercury's celosia vertex shader does. Hand-written, MIT.

source_filename = "sincos_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.0.0"

declare float @air.fast_sincos.f32(float, ptr nocapture) local_unnamed_addr

define <{ <4 x float> }> @sincos_fs(<4 x float> %pos, ptr addrspace(2) %glo) local_unnamed_addr {
  %cp = alloca float, align 4
  %x = load float, ptr addrspace(2) %glo, align 4
  %s = call fast float @air.fast_sincos.f32(float %x, ptr %cp)
  %co = load float, ptr %cp, align 4
  %r0 = insertelement <4 x float> zeroinitializer, float %s, i64 0
  %r = insertelement <4 x float> %r0, float %co, i64 1
  %o = insertvalue <{ <4 x float> }> undef, <4 x float> %r, 0
  ret <{ <4 x float> }> %o
}

!air.fragment = !{!0}
!air.version = !{!10}
!air.language_version = !{!11}

!0 = !{ptr @sincos_fs, !1, !3}
!1 = !{!2}
!2 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"color"}
!3 = !{!4, !5}
!4 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_unused", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!5 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 64, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 64, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float", !"air.arg_name", !"glo"}
!10 = !{i32 2, i32 5, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
