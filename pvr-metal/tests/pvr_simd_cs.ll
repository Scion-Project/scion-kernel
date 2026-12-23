; pvr_simd_cs: SIMD-group and quad functions of Metal that no shader of Apple's in docs/air.md calls, 16 words a thread.
;
;     kernel void pvr_simd_cs(device uint *out [[buffer(0)]], uint gid [[thread_position_in_grid]],
;                            uint lane [[thread_index_in_simdgroup]])
;     {
;       uint v = gid * 0x01010101 + 7, f = ~v, odd = 2 * lane + 1;
;       device uint *o = out + 16 * gid;
;       o[0] = simd_shuffle_and_fill_down(v, f, 2, 8);
;       o[1] = simd_shuffle_and_fill_up(v, f, 2, 8);
;       o[2] = simd_shuffle_and_fill_down(v, f, 5, 32);
;       o[3] = simd_shuffle_rotate_down(v, 3);
;       o[4] = simd_shuffle_rotate_up(v, 3);
;       o[5] = quad_shuffle_rotate_up(v, 1);
;       o[6] = quad_shuffle_and_fill_up(v, f, 1, 4);
;       o[7] = simd_product(odd);
;       o[8] = simd_xor(v);
;       o[9] = simd_prefix_inclusive_sum(v);
;       o[10] = quad_sum(v);
;       o[11] = quad_max(v);
;       o[12] = quad_broadcast_first(v);
;       o[13] = quad_is_first();
;       o[14] = quad_all(gid % 3 != 0);
;       o[15] = quad_any(gid % 7 == 0);
;     }
;
; Hand-written, ours, MIT; the metadata's shape is Apple's convention, as in mm_ballot_cs.ll.

source_filename = "pvr_simd_cs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

declare i32 @air.simd_shuffle_and_fill_down.i32(i32, i32, i16, i16)
declare i32 @air.simd_shuffle_and_fill_up.i32(i32, i32, i16, i16)
declare i32 @air.simd_shuffle_rotate_down.i32(i32, i16)
declare i32 @air.simd_shuffle_rotate_up.i32(i32, i16)
declare i32 @air.quad_shuffle_rotate_up.i32(i32, i16)
declare i32 @air.quad_shuffle_and_fill_up.i32(i32, i32, i16, i16)
declare i32 @air.simd_product.u.i32(i32)
declare i32 @air.simd_xor.u.i32(i32)
declare i32 @air.simd_prefix_inclusive_sum.u.i32(i32)
declare i32 @air.quad_sum.u.i32(i32)
declare i32 @air.quad_max.u.i32(i32)
declare i32 @air.quad_broadcast_first.i32(i32)
declare i1 @air.quad_is_first()
declare i1 @air.quad_all(i1)
declare i1 @air.quad_any(i1)

define void @pvr_simd_cs(ptr addrspace(1) %out, i32 %gid, i32 %lane) local_unnamed_addr {
  %m = mul i32 %gid, 16843009
  %v = add i32 %m, 7
  %f = xor i32 %v, -1
  %twice = shl i32 %lane, 1
  %odd = or i32 %twice, 1
  %three = urem i32 %gid, 3
  %not3 = icmp ne i32 %three, 0
  %seven = urem i32 %gid, 7
  %is7 = icmp eq i32 %seven, 0
  %g = zext i32 %gid to i64
  %row = shl i64 %g, 4
  %r0 = tail call i32 @air.simd_shuffle_and_fill_down.i32(i32 %v, i32 %f, i16 2, i16 8)
  %at0 = add i64 %row, 0
  %p0 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at0
  store i32 %r0, ptr addrspace(1) %p0, align 4
  %r1 = tail call i32 @air.simd_shuffle_and_fill_up.i32(i32 %v, i32 %f, i16 2, i16 8)
  %at1 = add i64 %row, 1
  %p1 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at1
  store i32 %r1, ptr addrspace(1) %p1, align 4
  %r2 = tail call i32 @air.simd_shuffle_and_fill_down.i32(i32 %v, i32 %f, i16 5, i16 32)
  %at2 = add i64 %row, 2
  %p2 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at2
  store i32 %r2, ptr addrspace(1) %p2, align 4
  %r3 = tail call i32 @air.simd_shuffle_rotate_down.i32(i32 %v, i16 3)
  %at3 = add i64 %row, 3
  %p3 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at3
  store i32 %r3, ptr addrspace(1) %p3, align 4
  %r4 = tail call i32 @air.simd_shuffle_rotate_up.i32(i32 %v, i16 3)
  %at4 = add i64 %row, 4
  %p4 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at4
  store i32 %r4, ptr addrspace(1) %p4, align 4
  %r5 = tail call i32 @air.quad_shuffle_rotate_up.i32(i32 %v, i16 1)
  %at5 = add i64 %row, 5
  %p5 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at5
  store i32 %r5, ptr addrspace(1) %p5, align 4
  %r6 = tail call i32 @air.quad_shuffle_and_fill_up.i32(i32 %v, i32 %f, i16 1, i16 4)
  %at6 = add i64 %row, 6
  %p6 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at6
  store i32 %r6, ptr addrspace(1) %p6, align 4
  %r7 = tail call i32 @air.simd_product.u.i32(i32 %odd)
  %at7 = add i64 %row, 7
  %p7 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at7
  store i32 %r7, ptr addrspace(1) %p7, align 4
  %r8 = tail call i32 @air.simd_xor.u.i32(i32 %v)
  %at8 = add i64 %row, 8
  %p8 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at8
  store i32 %r8, ptr addrspace(1) %p8, align 4
  %r9 = tail call i32 @air.simd_prefix_inclusive_sum.u.i32(i32 %v)
  %at9 = add i64 %row, 9
  %p9 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at9
  store i32 %r9, ptr addrspace(1) %p9, align 4
  %r10 = tail call i32 @air.quad_sum.u.i32(i32 %v)
  %at10 = add i64 %row, 10
  %p10 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at10
  store i32 %r10, ptr addrspace(1) %p10, align 4
  %r11 = tail call i32 @air.quad_max.u.i32(i32 %v)
  %at11 = add i64 %row, 11
  %p11 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at11
  store i32 %r11, ptr addrspace(1) %p11, align 4
  %r12 = tail call i32 @air.quad_broadcast_first.i32(i32 %v)
  %at12 = add i64 %row, 12
  %p12 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at12
  store i32 %r12, ptr addrspace(1) %p12, align 4
  %c13 = tail call i1 @air.quad_is_first()
  %r13 = zext i1 %c13 to i32
  %at13 = add i64 %row, 13
  %p13 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at13
  store i32 %r13, ptr addrspace(1) %p13, align 4
  %c14 = tail call i1 @air.quad_all(i1 %not3)
  %r14 = zext i1 %c14 to i32
  %at14 = add i64 %row, 14
  %p14 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at14
  store i32 %r14, ptr addrspace(1) %p14, align 4
  %c15 = tail call i1 @air.quad_any(i1 %is7)
  %r15 = zext i1 %c15 to i32
  %at15 = add i64 %row, 15
  %p15 = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %at15
  store i32 %r15, ptr addrspace(1) %p15, align 4
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @pvr_simd_cs, !3, !4}
!3 = !{}
!4 = !{!5, !6, !7}
!5 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!6 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"gid"}
!7 = !{i32 2, !"air.thread_index_in_simdgroup", !"air.arg_type_name", !"uint", !"air.arg_name", !"lane"}
