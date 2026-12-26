; mm_cubetexel_cs: a kernel that reads a cube's texels by x, y and side, which Bifrost's texture instruction cannot: refused by
; name (mm_air_unsupported). As the LLVM IR a Metal compiler would emit for
;
;     kernel void mm_cubetexel_cs(texturecube<float, access::read> in [[texture(0)]], device float4 *out [[buffer(0)]],
;                                 uint gid [[thread_position_in_grid]])
;     {
;       out[gid] = in.read(uint2(gid, 0), 1);
;     }
;
; Hand-written, ours, MIT: only the SHAPE of the metadata and of the intrinsic signature is Apple's convention.
source_filename = "mm_cubetexel_cs"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios16.5.0"

declare { <4 x float>, i8 } @air.read_texture_cube.v4f32(ptr addrspace(1), <2 x i32>, i32, i32, i32)

define void @mm_cubetexel_cs(ptr addrspace(1) %in, ptr addrspace(1) %out, i32 %gid) local_unnamed_addr {
  %at = insertelement <2 x i32> zeroinitializer, i32 %gid, i64 0
  %r = tail call { <4 x float>, i8 } @air.read_texture_cube.v4f32(ptr addrspace(1) %in, <2 x i32> %at, i32 1, i32 0, i32 1)
  %v = extractvalue { <4 x float>, i8 } %r, 0
  %t = zext i32 %gid to i64
  %po = getelementptr inbounds <4 x float>, ptr addrspace(1) %out, i64 %t
  store <4 x float> %v, ptr addrspace(1) %po, align 16
  ret void
}

!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}

!0 = !{i32 2, i32 5, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{ptr @mm_cubetexel_cs, !3, !4}
!3 = !{}
!4 = !{!5, !6, !7}
!5 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.read", !"air.arg_type_name", !"texturecube<float, read>", !"air.arg_name", !"in"}
!6 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"out"}
!7 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"gid"}
