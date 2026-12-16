; fc_specialize_fs: exercises Metal function constant specialisation across scalar
; and vector types (bool, char, uchar, short, ushort, int, uint, long, half, float,
; bool4, uint3, half2, int4, float4, ulong2), required vs optional, dead-branch
; folding via UBO reads in each arm, and is_function_constant_defined().
; Hand-written, MIT.

source_filename = "fc_specialize_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

@fc_bool.MTL_FC_INIT_0 = internal addrspace(2) externally_initialized constant i8 undef, section "air.fc_initializer", align 1
@fc_int.MTL_FC_INIT_1 = internal addrspace(2) externally_initialized constant i32 undef, section "air.fc_initializer", align 4
@fc_uint.MTL_FC_INIT_2 = internal addrspace(2) externally_initialized constant i32 undef, section "air.fc_initializer", align 4
@fc_float.MTL_FC_INIT_3 = internal addrspace(2) externally_initialized constant float undef, section "air.fc_initializer", align 4
@fc_half.MTL_FC_INIT_4 = internal addrspace(2) externally_initialized constant half undef, section "air.fc_initializer", align 2
@fc_short.MTL_FC_INIT_5 = internal addrspace(2) externally_initialized constant i16 undef, section "air.fc_initializer", align 2
@fc_ushort.MTL_FC_INIT_6 = internal addrspace(2) externally_initialized constant i16 undef, section "air.fc_initializer", align 2
@fc_char.MTL_FC_INIT_7 = internal addrspace(2) externally_initialized constant i8 undef, section "air.fc_initializer", align 1
@fc_uchar.MTL_FC_INIT_8 = internal addrspace(2) externally_initialized constant i8 undef, section "air.fc_initializer", align 1
@fc_vec4.MTL_FC_INIT_9 = internal addrspace(2) externally_initialized constant <4 x float> undef, section "air.fc_initializer", align 16
@fc_ivec4.MTL_FC_INIT_10 = internal addrspace(2) externally_initialized constant <4 x i32> undef, section "air.fc_initializer", align 16
@fc_uvec3.MTL_FC_INIT_11 = internal addrspace(2) externally_initialized constant <3 x i32> undef, section "air.fc_initializer", align 16
@fc_hvec2.MTL_FC_INIT_12 = internal addrspace(2) externally_initialized constant <2 x half> undef, section "air.fc_initializer", align 4
@fc_bvec4.MTL_FC_INIT_13 = internal addrspace(2) externally_initialized constant <4 x i8> undef, section "air.fc_initializer", align 4
@fc_long.MTL_FC_INIT_14 = internal addrspace(2) externally_initialized constant i64 undef, section "air.fc_initializer", align 8
@fc_ulvec2.MTL_FC_INIT_15 = internal addrspace(2) externally_initialized constant <2 x i64> undef, section "air.fc_initializer", align 16

declare i1 @air.is_function_constant_defined(ptr addrspace(2) nocapture) local_unnamed_addr

define <{ <4 x float> }> @fc_specialize_fs(ptr addrspace(2) %0, ptr addrspace(2) %1, ptr addrspace(2) %2) local_unnamed_addr {
  %b_raw = load i8, ptr addrspace(2) @fc_bool.MTL_FC_INIT_0, align 1
  %b = trunc i8 %b_raw to i1
  br i1 %b, label %4, label %5

4:                                                ; preds = %3
  %t_val = load float, ptr addrspace(2) %0, align 4
  br label %6

5:                                                ; preds = %3
  %e_val = load float, ptr addrspace(2) %1, align 4
  br label %6

6:                                                ; preds = %5, %4
  %arm = phi float [ %t_val, %4 ], [ %e_val, %5 ]
  %def_u = call i1 @air.is_function_constant_defined(ptr addrspace(2) @fc_uint.MTL_FC_INIT_2)
  %u_val = load i32, ptr addrspace(2) @fc_uint.MTL_FC_INIT_2, align 4
  %i_val = load i32, ptr addrspace(2) @fc_int.MTL_FC_INIT_1, align 4
  %f_val = load float, ptr addrspace(2) @fc_float.MTL_FC_INIT_3, align 4
  %fcmp = fcmp ogt float %f_val, 2.000000e+00
  br i1 %fcmp, label %7, label %8

7:                                                ; preds = %6
  %fg_val = load float, ptr addrspace(2) %2, align 4
  br label %9

8:                                                ; preds = %6
  br label %9

9:                                                ; preds = %8, %7
  %f_arm = phi float [ %fg_val, %7 ], [ 0.000000e+00, %8 ]
  %h_val = load half, ptr addrspace(2) @fc_half.MTL_FC_INIT_4, align 2
  %s_val = load i16, ptr addrspace(2) @fc_short.MTL_FC_INIT_5, align 2
  %us_val = load i16, ptr addrspace(2) @fc_ushort.MTL_FC_INIT_6, align 2
  %c_val = load i8, ptr addrspace(2) @fc_char.MTL_FC_INIT_7, align 1
  %uc_val = load i8, ptr addrspace(2) @fc_uchar.MTL_FC_INIT_8, align 1
  %fv4 = load <4 x float>, ptr addrspace(2) @fc_vec4.MTL_FC_INIT_9, align 16
  %iv4 = load <4 x i32>, ptr addrspace(2) @fc_ivec4.MTL_FC_INIT_10, align 16
  %uv3 = load <3 x i32>, ptr addrspace(2) @fc_uvec3.MTL_FC_INIT_11, align 16
  %hv2 = load <2 x half>, ptr addrspace(2) @fc_hvec2.MTL_FC_INIT_12, align 4
  %bv4 = load <4 x i8>, ptr addrspace(2) @fc_bvec4.MTL_FC_INIT_13, align 4
  %l_val = load i64, ptr addrspace(2) @fc_long.MTL_FC_INIT_14, align 8
  %ulv2 = load <2 x i64>, ptr addrspace(2) @fc_ulvec2.MTL_FC_INIT_15, align 16

  %s32 = sext i16 %s_val to i32
  %us32 = zext i16 %us_val to i32
  %c32 = sext i8 %c_val to i32
  %uc32 = zext i8 %uc_val to i32
  %iv0 = extractelement <4 x i32> %iv4, i32 3
  %uv0 = extractelement <3 x i32> %uv3, i32 2
  %bv0 = extractelement <4 x i8> %bv4, i32 2
  %bv32 = zext i8 %bv0 to i32
  %l32 = trunc i64 %l_val to i32
  %ul0 = extractelement <2 x i64> %ulv2, i32 1
  %ul32 = trunc i64 %ul0 to i32

  %sum1 = add i32 %i_val, %u_val
  %sum2 = add i32 %sum1, %s32
  %sum3 = add i32 %sum2, %us32
  %sum4 = add i32 %sum3, %c32
  %sum5 = add i32 %sum4, %uc32
  %sum6 = add i32 %sum5, %iv0
  %sum7 = add i32 %sum6, %uv0
  %sum8 = add i32 %sum7, %bv32
  %sum9 = add i32 %sum8, %l32
  %sum10 = add i32 %sum9, %ul32
  %sumf = sitofp i32 %sum10 to float

  %hf = fpext half %h_val to float
  %hv1 = extractelement <2 x half> %hv2, i32 1
  %hv1f = fpext half %hv1 to float
  %fv3 = extractelement <4 x float> %fv4, i32 3
  %r0 = fadd float %arm, %f_val
  %r0b = fadd float %r0, %f_arm
  %r1 = fadd float %r0b, %hf
  %r2 = fadd float %r1, %hv1f
  %r3 = fadd float %r2, %fv3
  %r4 = fadd float %r3, %sumf
  %def_f = select i1 %def_u, float 1.000000e+00, float 0.000000e+00

  %fv_add = insertelement <4 x float> %fv4, float %r4, i32 0
  %fv_fin = insertelement <4 x float> %fv_add, float %def_f, i32 1
  %ret = insertvalue <{ <4 x float> }> undef, <4 x float> %fv_fin, 0
  ret <{ <4 x float> }> %ret
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.fragment = !{!2}
!air.function_constants = !{!10, !11, !12, !13, !14, !15, !16, !17, !18, !19, !20, !21, !22, !23, !24, !25}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @fc_specialize_fs, !3, !5}
!3 = !{!4}
!4 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"out"}
!5 = !{!6, !7, !8}
!6 = !{i32 0, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_name", !"float", !"air.arg_name", !"u0"}
!7 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_name", !"float", !"air.arg_name", !"u1"}
!8 = !{i32 2, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 2, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_name", !"float", !"air.arg_name", !"u2"}

!10 = !{ptr addrspace(2) @fc_bool.MTL_FC_INIT_0, !"bool", !"fc_bool", i32 0, i1 false}
!11 = !{ptr addrspace(2) @fc_int.MTL_FC_INIT_1, !"int", !"fc_int", i32 1, i1 true}
!12 = !{ptr addrspace(2) @fc_uint.MTL_FC_INIT_2, !"uint", !"fc_uint", i32 2, i1 false}
!13 = !{ptr addrspace(2) @fc_float.MTL_FC_INIT_3, !"float", !"fc_float", i32 3, i1 true}
!14 = !{ptr addrspace(2) @fc_half.MTL_FC_INIT_4, !"half", !"fc_half", i32 4, i1 false}
!15 = !{ptr addrspace(2) @fc_short.MTL_FC_INIT_5, !"short", !"fc_short", i32 5, i1 false}
!16 = !{ptr addrspace(2) @fc_ushort.MTL_FC_INIT_6, !"ushort", !"fc_ushort", i32 6, i1 false}
!17 = !{ptr addrspace(2) @fc_char.MTL_FC_INIT_7, !"char", !"fc_char", i32 7, i1 false}
!18 = !{ptr addrspace(2) @fc_uchar.MTL_FC_INIT_8, !"uchar", !"fc_uchar", i32 8, i1 false}
!19 = !{ptr addrspace(2) @fc_vec4.MTL_FC_INIT_9, !"float4", !"fc_vec4", i32 9, i1 true}
!20 = !{ptr addrspace(2) @fc_ivec4.MTL_FC_INIT_10, !"int4", !"fc_ivec4", i32 10, i1 false}
!21 = !{ptr addrspace(2) @fc_uvec3.MTL_FC_INIT_11, !"uint3", !"fc_uvec3", i32 11, i1 false}
!22 = !{ptr addrspace(2) @fc_hvec2.MTL_FC_INIT_12, !"half2", !"fc_hvec2", i32 12, i1 false}
!23 = !{ptr addrspace(2) @fc_bvec4.MTL_FC_INIT_13, !"bool4", !"fc_bvec4", i32 13, i1 false}
!24 = !{ptr addrspace(2) @fc_long.MTL_FC_INIT_14, !"long", !"fc_long", i32 14, i1 false}
!25 = !{ptr addrspace(2) @fc_ulvec2.MTL_FC_INIT_15, !"ulong2", !"fc_ulvec2", i32 15, i1 false}
