; SPDX-License-Identifier: MIT
; fc_iface_fs: an argument and outputs under [[function_constant]] predicates
; (the air.function_constant key in their interface nodes, naming a
; __metal_implicit_fc_pred byte that the module's air.static_init stores from a
; function constant through air.normalize_function_constant_predicate).
; With no constant supplied, cfg is 0: pred0 is false, so the tint input is
; absent (undef) and render target 2 is absent; pred1 is true, so render target
; 1 is present. The function table (bit 2, clear in both runs of
; air_fcif_test) is absent and handed on to a module function
; (RenderBox uber_fragment does this). Render target 3's predicate is a phi
; after a branch on air.is_function_constant_defined, as QuartzCore's GL uber
; shaders decide theirs: cfg not supplied, so it is absent. The dest input
; reads a render target (framebuffer fetch) under pred0, at a `[[color(expr)]]`
; index clang leaves in __metal_implicit_attr_int_expr_0 for air.static_init to
; store ((cfg >> 1) & 1: target 0 with cfg=1, target 1 with cfg=3, as RenderBox's
; filter_distance_fragment does). Hand-written, MIT.

source_filename = "fc_iface_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.0.0"

@cfg.MTL_FC_INIT_0 = internal addrspace(2) externally_initialized constant i32 undef, section "air.fc_initializer", align 4
@__metal_implicit_fc_pred_0 = internal addrspace(2) global i8 0, align 1
@__metal_implicit_fc_pred_1 = internal addrspace(2) global i8 0, align 1
@__metal_implicit_fc_pred_2 = internal addrspace(2) global i8 0, align 1
@__metal_implicit_fc_pred_3 = internal addrspace(2) global i8 0, align 1
@_ZL32__metal_implicit_attr_int_expr_0 = internal addrspace(2) global i32 0, align 4
@llvm.global_ctors = appending global [1 x { i32, ptr, ptr }] [{ i32, ptr, ptr } { i32 65535, ptr @fc_iface_init, ptr null }]

declare i8 @air.normalize_function_constant_predicate.i8(i8) local_unnamed_addr
declare i1 @air.is_function_constant_defined(ptr addrspace(2) nocapture) local_unnamed_addr

define internal void @fc_iface_init() section "air.static_init" {
  %v = load i32, ptr addrspace(2) @cfg.MTL_FC_INIT_0, align 4
  %a = and i32 %v, 1
  %b = trunc i32 %a to i8
  %p0 = tail call i8 @air.normalize_function_constant_predicate.i8(i8 %b)
  store i8 %p0, ptr addrspace(2) @__metal_implicit_fc_pred_0, align 1
  %rt1 = lshr i32 %v, 1
  %rt = and i32 %rt1, 1
  store i32 %rt, ptr addrspace(2) @_ZL32__metal_implicit_attr_int_expr_0, align 4
  %z = icmp eq i32 %a, 0
  %zb = zext i1 %z to i8
  %p1 = tail call i8 @air.normalize_function_constant_predicate.i8(i8 %zb)
  store i8 %p1, ptr addrspace(2) @__metal_implicit_fc_pred_1, align 1
  %f4 = lshr i32 %v, 2
  %f1 = and i32 %f4, 1
  %fb = trunc i32 %f1 to i8
  %p3 = tail call i8 @air.normalize_function_constant_predicate.i8(i8 %fb)
  store i8 %p3, ptr addrspace(2) @__metal_implicit_fc_pred_3, align 1
  %def = tail call i1 @air.is_function_constant_defined(ptr addrspace(2) @cfg.MTL_FC_INIT_0)
  br i1 %def, label %given, label %join
given:
  %two = and i32 %v, 2
  %has = icmp ne i32 %two, 0
  %hb = zext i1 %has to i8
  br label %join
join:
  %q = phi i8 [ 0, %0 ], [ %hb, %given ]
  %p2 = tail call i8 @air.normalize_function_constant_predicate.i8(i8 %q)
  store i8 %p2, ptr addrspace(2) @__metal_implicit_fc_pred_2, align 1
  ret void
}

define internal <4 x float> @scale(<4 x float> %v, ptr addrspace(1) %fns) {
  %w = fmul <4 x float> %v, <float 2.0, float 2.0, float 2.0, float 2.0>
  ret <4 x float> %w
}

define <{ <4 x float>, <4 x float>, <4 x float>, <4 x float> }> @fc_iface_fs(<4 x float> %pos, <4 x float> %tint, ptr addrspace(2) %glo, ptr addrspace(1) %fns, <4 x float> %dest, { <4 x float>, float } %agg) local_unnamed_addr {
  %c0 = load <4 x float>, ptr addrspace(2) %glo, align 16
  %c = call <4 x float> @scale(<4 x float> %c0, ptr addrspace(1) %fns)
  %a0 = extractvalue { <4 x float>, float } %agg, 0
  %p3 = load i8, ptr addrspace(2) @__metal_implicit_fc_pred_3, align 1
  %p3b = icmp ne i8 %p3, 0
  %a = select i1 %p3b, <4 x float> %a0, <4 x float> zeroinitializer
  %c1 = fadd <4 x float> %c, %a
  %t0 = fmul <4 x float> %c1, %tint
  %t = fadd <4 x float> %t0, %dest
  %o0 = insertvalue <{ <4 x float>, <4 x float>, <4 x float>, <4 x float> }> undef, <4 x float> %c1, 0
  %o1 = insertvalue <{ <4 x float>, <4 x float>, <4 x float>, <4 x float> }> %o0, <4 x float> %c1, 1
  %o2 = insertvalue <{ <4 x float>, <4 x float>, <4 x float>, <4 x float> }> %o1, <4 x float> %t, 2
  %o3 = insertvalue <{ <4 x float>, <4 x float>, <4 x float>, <4 x float> }> %o2, <4 x float> %c0, 3
  ret <{ <4 x float>, <4 x float>, <4 x float>, <4 x float> }> %o3
}

!air.fragment = !{!0}
!air.function_constants = !{!20}
!air.version = !{!10}
!air.language_version = !{!11}

!0 = !{ptr @fc_iface_fs, !1, !5}
!1 = !{!2, !3, !4, !15}
!15 = !{!"air.function_constant", !14, !"air.render_target", i32 3, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"given"}
!2 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"base"}
!3 = !{!"air.function_constant", !13, !"air.render_target", i32 1, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"copy"}
!4 = !{!"air.function_constant", !12, !"air.render_target", i32 2, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"tinted"}
!5 = !{!6, !7, !8, !9, !17, !18}
!6 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_unused", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!7 = !{i32 1, !"air.function_constant", !12, !"air.fragment_input", !"generated(4tintDv4_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"tint"}
!8 = !{i32 2, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"glo"}
!9 = !{i32 3, !"air.function_constant", !16, !"air.visible_function_table", !"air.location_index", i32 1, i32 1, !"air.read", !"air.arg_type_name", !"visible_function_table", !"air.arg_name", !"fns"}
!10 = !{i32 2, i32 5, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
!12 = !{ptr addrspace(2) @__metal_implicit_fc_pred_0, !"bool", !"tinted"}
!13 = !{ptr addrspace(2) @__metal_implicit_fc_pred_1, !"bool", !"plain"}
!14 = !{ptr addrspace(2) @__metal_implicit_fc_pred_2, !"bool", !"given"}
!17 = !{i32 4, !"air.function_constant", !12, !"air.render_target", ptr addrspace(2) @_ZL32__metal_implicit_attr_int_expr_0, !"air.arg_type_name", !"float4", !"air.arg_name", !"dest"}
!18 = !{i32 5, !"air.function_constant", !16, !"air.imageblock_data", !"air.arg_type_name", !"CompositeView", !"air.arg_name", !"agg"}
!16 = !{ptr addrspace(2) @__metal_implicit_fc_pred_3, !"bool", !"custom"}
!20 = !{ptr addrspace(2) @cfg.MTL_FC_INIT_0, !"uint", !"cfg", i32 0, i1 false}
