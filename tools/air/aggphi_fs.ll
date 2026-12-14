; SPDX-License-Identifier: MIT
; aggphi_fs: a phi of a struct { <4 x half>, i8 } -- the shape
; air.sample_texture_* returns -- with a narrow i8 member, as RenderBox's
; blur and resolve shaders have: one edge brings a sample's own result, the
; other a struct built from a loaded byte. One register per number member. Hand-written, MIT.

source_filename = "aggphi_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.0.0"

declare { <4 x half>, i8 } @air.sample_texture_2d.v4f16(ptr addrspace(1) nocapture readonly, ptr addrspace(2) nocapture readonly, <2 x float>, i1, <2 x i32>, i1, float, float, i32) local_unnamed_addr

define <{ <4 x float> }> @aggphi_fs(<4 x float> %pos, ptr addrspace(2) %glo, ptr addrspace(1) %tex, ptr addrspace(2) %smp) local_unnamed_addr {
entry:
  %k = load i32, ptr addrspace(2) %glo, align 4
  %c = icmp sgt i32 %k, 0
  %bp = getelementptr inbounds i8, ptr addrspace(2) %glo, i64 32
  %b = load i8, ptr addrspace(2) %bp, align 1
  br i1 %c, label %a, label %z
a:
  %uv = shufflevector <4 x float> %pos, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %sa = tail call { <4 x half>, i8 } @air.sample_texture_2d.v4f16(ptr addrspace(1) %tex, ptr addrspace(2) %smp, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  br label %j
z:
  %hz = fneg <4 x half> <half 0xH3C00, half 0xH3C00, half 0xH3C00, half 0xH3C00>
  %b2 = add i8 %b, 1
  %sz0 = insertvalue { <4 x half>, i8 } undef, <4 x half> %hz, 0
  %sz = insertvalue { <4 x half>, i8 } %sz0, i8 %b2, 1
  br label %j
j:
  %s = phi { <4 x half>, i8 } [ %sa, %a ], [ %sz, %z ]
  %h = extractvalue { <4 x half>, i8 } %s, 0
  %r8 = extractvalue { <4 x half>, i8 } %s, 1
  %f = fpext <4 x half> %h to <4 x float>
  %rf = uitofp i8 %r8 to float
  %r = insertelement <4 x float> %f, float %rf, i64 3
  %o = insertvalue <{ <4 x float> }> undef, <4 x float> %r, 0
  ret <{ <4 x float> }> %o
}

!air.fragment = !{!0}
!air.version = !{!10}
!air.language_version = !{!11}

!0 = !{ptr @aggphi_fs, !1, !3}
!1 = !{!2}
!2 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"color"}
!3 = !{!4, !5, !6, !7}
!6 = !{i32 2, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<half, sample>", !"air.arg_name", !"tex"}
!7 = !{i32 3, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"smp"}
!4 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!5 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 64, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 64, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float", !"air.arg_name", !"glo"}
!10 = !{i32 2, i32 5, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
