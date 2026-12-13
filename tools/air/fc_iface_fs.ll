; SPDX-License-Identifier: MIT
; fc_iface_fs: an argument and outputs under [[function_constant]] predicates
; (the air.function_constant key in their interface nodes, naming a
; __metal_implicit_fc_pred byte that the module's air.static_init stores from a
; function constant through air.normalize_function_constant_predicate).
; With no constant supplied, cfg is 0: pred0 is false, so the tint input is
; absent (undef) and render target 2 is absent; pred1 is true, so render target
; 1 is present. The absent function table is handed on to a module function
; (RenderBox uber_fragment does this). Hand-written, MIT.

source_filename = "fc_iface_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.0.0"

@cfg.MTL_FC_INIT_0 = internal addrspace(2) externally_initialized constant i32 undef, section "air.fc_initializer", align 4
@__metal_implicit_fc_pred_0 = internal addrspace(2) global i8 0, align 1
@__metal_implicit_fc_pred_1 = internal addrspace(2) global i8 0, align 1
@llvm.global_ctors = appending global [1 x { i32, ptr, ptr }] [{ i32, ptr, ptr } { i32 65535, ptr @fc_iface_init, ptr null }]

declare i8 @air.normalize_function_constant_predicate.i8(i8) local_unnamed_addr

define internal void @fc_iface_init() section "air.static_init" {
  %v = load i32, ptr addrspace(2) @cfg.MTL_FC_INIT_0, align 4
  %a = and i32 %v, 1
  %b = trunc i32 %a to i8
  %p0 = tail call i8 @air.normalize_function_constant_predicate.i8(i8 %b)
  store i8 %p0, ptr addrspace(2) @__metal_implicit_fc_pred_0, align 1
  %z = icmp eq i32 %a, 0
  %zb = zext i1 %z to i8
  %p1 = tail call i8 @air.normalize_function_constant_predicate.i8(i8 %zb)
  store i8 %p1, ptr addrspace(2) @__metal_implicit_fc_pred_1, align 1
  ret void
}

define internal <4 x float> @scale(<4 x float> %v, ptr addrspace(1) %fns) {
  %w = fmul <4 x float> %v, <float 2.0, float 2.0, float 2.0, float 2.0>
  ret <4 x float> %w
}

define <{ <4 x float>, <4 x float>, <4 x float> }> @fc_iface_fs(<4 x float> %pos, <4 x float> %tint, ptr addrspace(2) %glo, ptr addrspace(1) %fns) local_unnamed_addr {
  %c0 = load <4 x float>, ptr addrspace(2) %glo, align 16
  %c = call <4 x float> @scale(<4 x float> %c0, ptr addrspace(1) %fns)
  %t = fmul <4 x float> %c, %tint
  %o0 = insertvalue <{ <4 x float>, <4 x float>, <4 x float> }> undef, <4 x float> %c, 0
  %o1 = insertvalue <{ <4 x float>, <4 x float>, <4 x float> }> %o0, <4 x float> %c, 1
  %o2 = insertvalue <{ <4 x float>, <4 x float>, <4 x float> }> %o1, <4 x float> %t, 2
  ret <{ <4 x float>, <4 x float>, <4 x float> }> %o2
}

!air.fragment = !{!0}
!air.function_constants = !{!20}
!air.version = !{!10}
!air.language_version = !{!11}

!0 = !{ptr @fc_iface_fs, !1, !5}
!1 = !{!2, !3, !4}
!2 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"base"}
!3 = !{!"air.function_constant", !13, !"air.render_target", i32 1, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"copy"}
!4 = !{!"air.function_constant", !12, !"air.render_target", i32 2, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"tinted"}
!5 = !{!6, !7, !8, !9}
!6 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_unused", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!7 = !{i32 1, !"air.function_constant", !12, !"air.fragment_input", !"generated(4tintDv4_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"tint"}
!8 = !{i32 2, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"glo"}
!9 = !{i32 3, !"air.function_constant", !12, !"air.visible_function_table", !"air.location_index", i32 1, i32 1, !"air.read", !"air.arg_type_name", !"visible_function_table", !"air.arg_name", !"fns"}
!10 = !{i32 2, i32 5, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
!12 = !{ptr addrspace(2) @__metal_implicit_fc_pred_0, !"bool", !"tinted"}
!13 = !{ptr addrspace(2) @__metal_implicit_fc_pred_1, !"bool", !"plain"}
!20 = !{ptr addrspace(2) @cfg.MTL_FC_INIT_0, !"uint", !"cfg", i32 0, i1 true}
