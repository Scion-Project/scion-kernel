; SPDX-License-Identifier: MIT
; ptrsel_fs: a select between two pointers into the SAME buffer, then a load
; through it, stepped round a loop by a phi (RenderBox's path_*_vertex binary
; search). One pointer whose byte offset is the select of the two offsets. Hand-written, MIT.

source_filename = "ptrsel_fs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.0.0"

define <{ <4 x float> }> @ptrsel_fs(<4 x float> %pos, ptr addrspace(2) %glo) local_unnamed_addr {
entry:
  br label %loop
loop:
  %p = phi ptr addrspace(2) [ %glo, %entry ], [ %next, %loop ]
  %i = phi i32 [ 0, %entry ], [ %i1, %loop ]
  %v = load float, ptr addrspace(2) %p, align 4
  %c = fcmp ogt float %v, 0.000000e+00
  %pa = getelementptr inbounds float, ptr addrspace(2) %p, i64 1
  %pb = getelementptr inbounds float, ptr addrspace(2) %p, i64 2
  %next = select i1 %c, ptr addrspace(2) %pa, ptr addrspace(2) %pb
  %i1 = add nuw nsw i32 %i, 1
  %more = icmp ult i32 %i1, 4
  br i1 %more, label %loop, label %done
done:
  %w = load float, ptr addrspace(2) %next, align 4
  %r = insertelement <4 x float> zeroinitializer, float %w, i64 0
  %o = insertvalue <{ <4 x float> }> undef, <4 x float> %r, 0
  ret <{ <4 x float> }> %o
}

!air.fragment = !{!0}
!air.version = !{!10}
!air.language_version = !{!11}

!0 = !{ptr @ptrsel_fs, !1, !3}
!1 = !{!2}
!2 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"color"}
!3 = !{!4, !5}
!4 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_unused", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!5 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 64, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 64, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float", !"air.arg_name", !"glo"}
!10 = !{i32 2, i32 5, i32 0}
!11 = !{!"Metal", i32 3, i32 0, i32 0}
