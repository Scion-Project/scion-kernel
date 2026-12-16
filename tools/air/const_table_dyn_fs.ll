; const_table_dyn_fs: constant lookup tables indexed dynamically from a UBO.
; Hand-written, MIT.

source_filename = "const_table_dyn_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

@lut_vec4 = internal addrspace(2) constant [4 x <4 x float>] [<4 x float> <float 1.000000e+00, float 2.000000e+00, float 3.000000e+00, float 4.000000e+00>, <4 x float> <float 5.000000e+00, float 6.000000e+00, float 7.000000e+00, float 8.000000e+00>, <4 x float> <float 2.500000e+00, float 3.500000e+00, float 4.500000e+00, float 5.500000e+00>, <4 x float> <float 9.000000e+00, float 1.000000e+01, float 1.100000e+01, float 1.200000e+01>], align 16
@lut_scale = internal addrspace(2) constant [4 x float] [float 1.250000e+00, float 2.500000e+00, float 3.750000e+00, float 5.000000e+00], align 4

define <{ <4 x float> }> @const_table_dyn_fs(ptr addrspace(2) %0) local_unnamed_addr {
  %idx = load i32, ptr addrspace(2) %0, align 4
  %i4 = and i32 %idx, 3
  %i4_64 = zext i32 %i4 to i64
  %is = xor i32 %i4, 1
  %is_64 = zext i32 %is to i64
  %pvec = getelementptr inbounds [4 x <4 x float>], ptr addrspace(2) @lut_vec4, i64 0, i64 %i4_64
  %vec = load <4 x float>, ptr addrspace(2) %pvec, align 16
  %pscale = getelementptr inbounds [4 x float], ptr addrspace(2) @lut_scale, i64 0, i64 %is_64
  %scale = load float, ptr addrspace(2) %pscale, align 4
  %s0 = insertelement <4 x float> undef, float %scale, i32 0
  %sv = shufflevector <4 x float> %s0, <4 x float> undef, <4 x i32> zeroinitializer
  %scaled = fmul <4 x float> %vec, %sv
  %ret = insertvalue <{ <4 x float> }> undef, <4 x float> %scaled, 0
  ret <{ <4 x float> }> %ret
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.fragment = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @const_table_dyn_fs, !3, !5}
!3 = !{!4}
!4 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"out"}
!5 = !{!6}
!6 = !{i32 0, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_name", !"int", !"air.arg_name", !"u0"}
