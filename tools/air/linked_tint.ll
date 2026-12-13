; SPDX-License-Identifier: MIT
; linked_tint: the [[visible]] function linked_fs calls, in a module of its own
; (a library made at run time, as RenderBox's custom blends are):
; half4 tint(half4 c, constant half4 *p, device void *unused) { return c * p[1]; }
; Hand-written, MIT.

source_filename = "linked_tint"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.0.0"

define <4 x half> @tint(<4 x half> %c, ptr addrspace(2) %p, ptr addrspace(1) %unused) {
  %g = getelementptr inbounds <4 x half>, ptr addrspace(2) %p, i64 1
  %k = load <4 x half>, ptr addrspace(2) %g, align 8
  %r = fmul <4 x half> %c, %k
  ret <4 x half> %r
}

!air.visible = !{!0}
!air.version = !{!10}
!air.language_version = !{!11}

!0 = !{ptr @tint, !1, !3}
!1 = !{!2}
!2 = !{!"air.visible_output", !"air.arg_type_name", !"half4"}
!3 = !{!4, !5, !6}
!4 = !{i32 0, !"air.visible_input", !"air.arg_type_name", !"half4", !"air.arg_name", !"c"}
!5 = !{i32 1, !"air.visible_input", !"air.arg_type_name", !"half4", !"air.arg_name", !"p"}
!6 = !{i32 2, !"air.visible_input", !"air.arg_type_name", !"void", !"air.arg_name", !"unused"}
!10 = !{i32 2, i32 5, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
