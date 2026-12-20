; SPDX-License-Identifier: MIT
; ret_u8_cs: a kernel calling a function of its module that returns a uchar
; (Recon3D's GenerateSurfels, iOS 27.3, issue #869). The return travelled
; through a uint deref, so the callee's 8-bit store failed NIR's validation
; after nir_inline_functions and killed the host compiler. bifrost-check.sh
; wants it to compile. Shaped like:
;
;     static uchar pick(uint x) { return x > 4 ? 7 : 3; }
;     kernel void ret_u8_cs(device uint *out [[buffer(0)]],
;                           uint gid [[thread_position_in_grid]])
;     {
;       out[gid] = pick(gid);
;     }
;
; Hand-written, MIT.

source_filename = "ret_u8_cs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

define internal i8 @pick(i32 %x) #0 {
  %c = icmp ugt i32 %x, 4
  %r = select i1 %c, i8 7, i8 3
  ret i8 %r
}

define void @ret_u8_cs(ptr addrspace(1) %out, i32 %gid) local_unnamed_addr {
  %v = call i8 @pick(i32 %gid)
  %z = zext i8 %v to i32
  %t = zext i32 %gid to i64
  %po = getelementptr inbounds i32, ptr addrspace(1) %out, i64 %t
  store i32 %z, ptr addrspace(1) %po, align 4
  ret void
}

attributes #0 = { noinline }

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @ret_u8_cs, !3, !4}
!3 = !{}
!4 = !{!5, !6}
!5 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!6 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"gid"}
