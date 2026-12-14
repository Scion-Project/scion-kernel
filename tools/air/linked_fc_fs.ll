; SPDX-License-Identifier: MIT
; linked_fc_fs: linked_fs's call of tint.MTL_VISIBLE_FN_REF on a path a function
; constant decides, in a function of the module the flags are handed to, as
; RenderBox's accumulator_color_fragment calls custom_blend only when its
; shader state's has_custom_blend bit is set. Metal links what specialisation
; leaves, so with custom (index 0) false the pipeline needs no linked function;
; with it true the call is live and tint has to be linked. Hand-written, MIT.

source_filename = "linked_fc_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.0.0"

@custom.MTL_FC_INIT_0 = internal addrspace(2) externally_initialized constant i8 undef, section "air.fc_initializer", align 1

declare <4 x half> @tint.MTL_VISIBLE_FN_REF(<4 x half>, ptr addrspace(2), ptr addrspace(1)) local_unnamed_addr

define internal fastcc <4 x half> @shade(<4 x half> %c, ptr addrspace(2) %glo, i32 %flags) {
  %bit = and i32 %flags, 1073741824
  %off = icmp eq i32 %bit, 0
  br i1 %off, label %done, label %call
call:
  %t = tail call <4 x half> @tint.MTL_VISIBLE_FN_REF(<4 x half> %c, ptr addrspace(2) %glo, ptr addrspace(1) null)
  br label %done
done:
  %r = phi <4 x half> [ %c, %0 ], [ %t, %call ]
  ret <4 x half> %r
}

define <{ <4 x half> }> @linked_fc_fs(<4 x float> %pos, ptr addrspace(2) %glo) local_unnamed_addr {
  %c = load <4 x half>, ptr addrspace(2) %glo, align 8
  %k8 = load i8, ptr addrspace(2) @custom.MTL_FC_INIT_0, align 1
  %k1 = and i8 %k8, 1
  %k = zext i8 %k1 to i32
  %flags = shl i32 %k, 30
  %r = call fastcc <4 x half> @shade(<4 x half> %c, ptr addrspace(2) %glo, i32 %flags)
  %o = insertvalue <{ <4 x half> }> undef, <4 x half> %r, 0
  ret <{ <4 x half> }> %o
}

!air.fragment = !{!0}
!air.visible_function_references = !{!6}
!air.function_constants = !{!7}
!air.version = !{!10}
!air.language_version = !{!11}

!0 = !{ptr @linked_fc_fs, !1, !3}
!1 = !{!2}
!2 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"half4", !"air.arg_name", !"color"}
!3 = !{!4, !5}
!4 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_unused", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!5 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"half4", !"air.arg_name", !"glo"}
!6 = !{!"air.visible_function_reference", ptr @tint.MTL_VISIBLE_FN_REF, !"tint"}
!7 = !{ptr addrspace(2) @custom.MTL_FC_INIT_0, !"bool", !"custom", i32 0, i1 false}
!10 = !{i32 2, i32 5, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
