; SPDX-License-Identifier: MIT
; cas_device_cs: Metal's atomic_compare_exchange_weak_explicit on a device atomic, the LLVM IR
; a Metal compiler emits for
;
;     uint e = 5;
;     r1 = compare_exchange(a, &e, 9);   // *a is 7: fails, *a stays 7, e becomes 7
;     e1 = e;
;     r2 = compare_exchange(a, &e, 9);   // succeeds: *a becomes 9, e stays 7
;     out[0..3] = r1, e1, r2, e;
;
; where r is the object's old value. air_cas_test.c runs it. Hand-written, MIT.

source_filename = "cas_device_cs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

declare i32 @air.atomic.global.cmpxchg.weak.i32(ptr addrspace(1), ptr, i32, i32, i32, i32, i1)

define void @cas_device_cs(ptr addrspace(1) %a, ptr addrspace(1) %out) local_unnamed_addr {
  %e = alloca i32, align 4
  store i32 5, ptr %e, align 4
  %r1 = call i32 @air.atomic.global.cmpxchg.weak.i32(ptr addrspace(1) %a, ptr %e, i32 9, i32 0, i32 0, i32 2, i1 true)
  %e1 = load i32, ptr %e, align 4
  %r2 = call i32 @air.atomic.global.cmpxchg.weak.i32(ptr addrspace(1) %a, ptr %e, i32 9, i32 0, i32 0, i32 2, i1 true)
  %e2 = load i32, ptr %e, align 4
  %p0 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 0
  store i32 %r1, ptr addrspace(1) %p0, align 4
  %p1 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 1
  store i32 %e1, ptr addrspace(1) %p1, align 4
  %p2 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 2
  store i32 %r2, ptr addrspace(1) %p2, align 4
  %p3 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 3
  store i32 %e2, ptr addrspace(1) %p3, align 4
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @cas_device_cs, !3, !4}
!3 = !{}
!4 = !{!5, !6}
!5 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"atomic_uint", !"air.arg_name", !"a"}
!6 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
