; mm_c16_fs: mm_ctex_fs with sixteen API samplers (0..15, the last one used) and a constexpr sampler of its own, which the
; translator numbers past the API's: 16. RenderBox's uber_fragment has this shape (20 Dec: "sampler 16 of uber_fragment
; (0..15)" refused SpringBoard's and the widgets' pipelines). Hand-written, ours, MIT: only the SHAPE of the metadata is
; Apple's convention.
source_filename = "mm_c16_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

@__air_sampler_state = internal addrspace(2) constant i64 34901797601036873, align 8

declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x float>, i1, <2 x i32>, i1, float, float, i32)

define <4 x float> @mm_c16_fs(<2 x float> %uv, ptr addrspace(1) %t, ptr addrspace(1) %u, ptr addrspace(2) %s0, ptr addrspace(2) %s1, ptr addrspace(2) %s2, ptr addrspace(2) %s3, ptr addrspace(2) %s4, ptr addrspace(2) %s5, ptr addrspace(2) %s6, ptr addrspace(2) %s7, ptr addrspace(2) %s8, ptr addrspace(2) %s9, ptr addrspace(2) %s10, ptr addrspace(2) %s11, ptr addrspace(2) %s12, ptr addrspace(2) %s13, ptr addrspace(2) %s14, ptr addrspace(2) %s15) local_unnamed_addr {
  %r0 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %t, ptr addrspace(2) @__air_sampler_state, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %v0 = extractvalue { <4 x float>, i8 } %r0, 0
  %r1 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %u, ptr addrspace(2) %s15, <2 x float> %uv, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %v1 = extractvalue { <4 x float>, i8 } %r1, 0
  %o = fadd <4 x float> %v0, %v1
  ret <4 x float> %o
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.fragment = !{!2}
!air.sampler_states = !{!10}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @mm_c16_fs, !3, !5}
!3 = !{!4}
!4 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!5 = !{!6, !7, !8, !20, !21, !22, !23, !24, !25, !26, !27, !28, !29, !30, !31, !32, !33, !34, !35}
!6 = !{i32 0, !"air.fragment_input", !"generated(2uvDv2_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!7 = !{i32 1, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!8 = !{i32 2, !"air.texture", !"air.location_index", i32 1, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"u"}
!20 = !{i32 3, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s0"}
!21 = !{i32 4, !"air.sampler", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s1"}
!22 = !{i32 5, !"air.sampler", !"air.location_index", i32 2, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s2"}
!23 = !{i32 6, !"air.sampler", !"air.location_index", i32 3, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s3"}
!24 = !{i32 7, !"air.sampler", !"air.location_index", i32 4, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s4"}
!25 = !{i32 8, !"air.sampler", !"air.location_index", i32 5, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s5"}
!26 = !{i32 9, !"air.sampler", !"air.location_index", i32 6, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s6"}
!27 = !{i32 10, !"air.sampler", !"air.location_index", i32 7, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s7"}
!28 = !{i32 11, !"air.sampler", !"air.location_index", i32 8, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s8"}
!29 = !{i32 12, !"air.sampler", !"air.location_index", i32 9, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s9"}
!30 = !{i32 13, !"air.sampler", !"air.location_index", i32 10, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s10"}
!31 = !{i32 14, !"air.sampler", !"air.location_index", i32 11, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s11"}
!32 = !{i32 15, !"air.sampler", !"air.location_index", i32 12, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s12"}
!33 = !{i32 16, !"air.sampler", !"air.location_index", i32 13, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s13"}
!34 = !{i32 17, !"air.sampler", !"air.location_index", i32 14, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s14"}
!35 = !{i32 18, !"air.sampler", !"air.location_index", i32 15, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s15"}
!10 = !{!"air.sampler_state", ptr addrspace(2) @__air_sampler_state}
