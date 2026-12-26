; tools/ios27/metal2/tests/air-stages/module.ll: test input for AirStages.h: the arguments of the functions of sample.metal (and
; of `fv`, whose attribute, buffer and texture index hang on function constants) in the metadata shape the Metal compiler gives
; them; the bodies do nothing. mkfixture.sh turns it into fixture.h.
target triple = "air64-apple-ios16.0.0"

@is_on = global i8 0
@where = global i32 0
define void @buffers() { ret void }
define void @textures() { ret void }
define void @set() { ret void }
define void @sets() { ret void }
define void @vs() { ret void }
define void @fs() { ret void }
define void @fv() { ret void }

!air.fragment = !{!72}
!air.kernel = !{!19, !37, !45, !106}
!air.vertex = !{!59, !81}
!0 = !{}
!1 = !{i32 0, i32 4, i32 3, !"float", !"__elems"}
!2 = !{i32 0, i32 4, i32 0, !"uint", !"__s"}
!3 = !{i32 0, i32 4, i32 6, !"int", !"a", !"air.struct_type_info", !1, i32 24, i32 12, i32 0, !"metal::array", !"b", i32 36, i32 2, i32 0, !"ushort", !"m", i32 40, i32 4, i32 0, !"int", !"g", !"air.struct_type_info", !2, i32 44, i32 4, i32 0, !"metal::_atomic", !"at", i32 48, i32 2, i32 0, !"bool2", !"bb", i32 52, i32 12, i32 0, !"packed_int3", !"pi", i32 64, i32 8, i32 0, !"long", !"l", i32 80, i32 16, i32 0, !"ulong2", !"ul", i32 96, i32 24, i32 0, !"half3x3", !"hm", i32 120, i32 1, i32 0, !"char", !"c", i32 124, i32 4, i32 4, !"ushort2", !"us"}
!4 = !{i32 0, i32 4, i32 0, !"float", !"f", i32 0, i32 4, i32 0, !"uint", !"u"}
!5 = !{!"air.struct_type_info", !3, i32 0, i32 144, i32 0, !"Deep", !"d", !"air.struct_type_info", !4, i32 144, i32 4, i32 0, !"Outer::(unnamed)", !"un"}
!6 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.struct_type_info", !5, !"air.arg_type_size", i32 160, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"Outer", !"air.arg_name", !"o"}
!7 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 160, !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !5, !"air.arg_type_size", i32 160, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"Outer", !"air.arg_name", !"c"}
!8 = !{i32 2, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_name", !"void", !"air.arg_name", !"v"}
!9 = !{i32 3, !"air.buffer", !"air.buffer_size", i32 2, !"air.location_index", i32 3, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 2, !"air.arg_type_align_size", i32 2, !"air.arg_type_name", !"ushort", !"air.arg_name", !"m"}
!10 = !{i32 4, !"air.buffer", !"air.location_index", i32 4, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.struct_type_info", !2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"metal::_atomic", !"air.arg_name", !"at"}
!11 = !{i32 5, !"air.buffer", !"air.buffer_size", i32 48, !"air.location_index", i32 5, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 48, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float3x3", !"air.arg_name", !"mm"}
!12 = !{i32 6, !"air.buffer", !"air.location_index", i32 6, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"int", !"air.arg_name", !"unused", !"air.arg_unused"}
!13 = !{i32 7, !"air.buffer", !"air.location_index", i32 7, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 12, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"packed_float3", !"air.arg_name", !"pf"}
!14 = !{i32 8, !"air.buffer", !"air.buffer_size", i32 1, !"air.location_index", i32 8, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 1, !"air.arg_type_align_size", i32 1, !"air.arg_type_name", !"bool", !"air.arg_name", !"b"}
!15 = !{i32 0, i32 4, i32 4, !"float", !"__elems"}
!16 = !{i32 9, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 9, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !15, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"metal::array", !"air.arg_name", !"fa"}
!17 = !{i32 10, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 3, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"tg"}
!18 = !{!6, !7, !8, !9, !10, !11, !12, !13, !14, !16, !17}
!19 = !{ptr @buffers, !0, !18}
!20 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture1d<float, sample>", !"air.arg_name", !"t0"}
!21 = !{i32 1, !"air.texture", !"air.location_index", i32 1, i32 1, !"air.sample", !"air.arg_type_name", !"texture1d_array<float, sample>", !"air.arg_name", !"t1", !"air.arg_unused"}
!22 = !{i32 2, !"air.texture", !"air.location_index", i32 2, i32 1, !"air.sample", !"air.arg_type_name", !"texture3d<half, sample>", !"air.arg_name", !"t2", !"air.arg_unused"}
!23 = !{i32 3, !"air.texture", !"air.location_index", i32 3, i32 1, !"air.sample", !"air.arg_type_name", !"texturecube<float, sample>", !"air.arg_name", !"t3", !"air.arg_unused"}
!24 = !{i32 4, !"air.texture", !"air.location_index", i32 4, i32 1, !"air.sample", !"air.arg_type_name", !"texturecube_array<float, sample>", !"air.arg_name", !"t4", !"air.arg_unused"}
!25 = !{i32 5, !"air.texture", !"air.location_index", i32 5, i32 1, !"air.read", !"air.arg_type_name", !"texture2d_ms<float, read>", !"air.arg_name", !"t5", !"air.arg_unused"}
!26 = !{i32 6, !"air.texture", !"air.location_index", i32 6, i32 1, !"air.sample", !"air.arg_type_name", !"depth2d_array<float, sample>", !"air.arg_name", !"t6", !"air.arg_unused"}
!27 = !{i32 7, !"air.texture", !"air.location_index", i32 7, i32 1, !"air.sample", !"air.arg_type_name", !"depthcube<float, sample>", !"air.arg_name", !"t7", !"air.arg_unused"}
!28 = !{i32 8, !"air.texture", !"air.location_index", i32 8, i32 1, !"air.read", !"air.arg_type_name", !"depth2d_ms<float, read>", !"air.arg_name", !"t8", !"air.arg_unused"}
!29 = !{i32 9, !"air.texture", !"air.location_index", i32 9, i32 1, !"air.read", !"air.arg_type_name", !"texture_buffer<int, read>", !"air.arg_name", !"t9", !"air.arg_unused"}
!30 = !{i32 10, !"air.texture", !"air.location_index", i32 10, i32 1, !"air.read_write", !"air.arg_type_name", !"texture2d<float, read_write>", !"air.arg_name", !"t10"}
!31 = !{i32 11, !"air.texture", !"air.location_index", i32 11, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<short, write>", !"air.arg_name", !"t11", !"air.arg_unused"}
!32 = !{i32 12, !"air.texture", !"air.location_index", i32 12, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d_array<ushort, sample>", !"air.arg_name", !"t12", !"air.arg_unused"}
!33 = !{i32 13, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!34 = !{i32 14, !"air.sampler", !"air.location_index", i32 3, i32 2, !"air.arg_type_name", !"array<sampler, 2>", !"air.arg_name", !"ss", !"air.arg_unused"}
!35 = !{i32 15, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"o"}
!36 = !{!20, !21, !22, !23, !24, !25, !26, !27, !28, !29, !30, !31, !32, !33, !34, !35}
!37 = !{ptr @textures, !0, !36}
!38 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!39 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"p"}
!40 = !{i32 2, !"air.sampler", !"air.location_index", i32 2, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!41 = !{i32 0, i32 8, i32 0, !"texture2d<float, sample>", !"t", !"air.indirect_argument", !38, i32 8, i32 8, i32 0, !"float", !"p", !"air.indirect_argument", !39, i32 16, i32 8, i32 0, !"sampler", !"s", !"air.indirect_argument", !40}
!42 = !{i32 0, !"air.indirect_buffer", !"air.buffer_size", i32 24, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !41, !"air.arg_type_size", i32 24, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"Arg", !"air.arg_name", !"g"}
!43 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"o"}
!44 = !{!42, !43}
!45 = !{ptr @set, !0, !44}
!46 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"p"}
!47 = !{!"air.vertex_output", !"generated(2uvDv2_f)", !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!48 = !{!46, !47}
!49 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float3", !"air.arg_name", !"p"}
!50 = !{i32 1, !"air.vertex_input", !"air.location_index", i32 3, i32 1, !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!51 = !{i32 2, !"air.vertex_input", !"air.location_index", i32 5, i32 1, !"air.arg_type_name", !"ushort4", !"air.arg_name", !"j"}
!52 = !{i32 3, !"air.vertex_input", !"air.location_index", i32 6, i32 1, !"air.arg_type_name", !"half4", !"air.arg_name", !"col"}
!53 = !{i32 0, i32 16, i32 0, !"float3", !"dir", i32 16, i32 4, i32 0, !"float", !"power", i32 20, i32 12, i32 0, !"packed_float3", !"col"}
!54 = !{i32 0, i32 64, i32 0, !"float4x4", !"mvp", i32 64, i32 48, i32 0, !"float3x3", !"n", i32 112, i32 16, i32 3, !"float4", !"c", i32 160, i32 4, i32 0, !"half2", !"h", !"air.struct_type_info", !53, i32 176, i32 32, i32 2, !"Light", !"lights", i32 240, i32 4, i32 0, !"uint", !"flags", i32 244, i32 1, i32 0, !"bool", !"on", i32 256, i32 32, i32 0, !"float2x4", !"m", i32 288, i32 4, i32 0, !"char3", !"ch"}
!55 = !{i32 4, !"air.buffer", !"air.buffer_size", i32 304, !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !54, !"air.arg_type_size", i32 304, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"U", !"air.arg_name", !"u"}
!56 = !{i32 5, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"raw"}
!57 = !{i32 6, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"id"}
!58 = !{!49, !50, !51, !52, !55, !56, !57}
!59 = !{ptr @vs, !48, !58}
!60 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!61 = !{!60}
!62 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"p", !"air.arg_unused"}
!63 = !{i32 1, !"air.fragment_input", !"generated(2uvDv2_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float2", !"air.arg_name", !"uv"}
!64 = !{i32 2, !"air.texture", !"air.location_index", i32 4, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<half, sample>", !"air.arg_name", !"t"}
!65 = !{i32 3, !"air.texture", !"air.location_index", i32 5, i32 1, !"air.sample", !"air.arg_type_name", !"depth2d<float, sample>", !"air.arg_name", !"d"}
!66 = !{i32 4, !"air.sampler", !"air.location_index", i32 2, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!67 = !{i32 5, !"air.buffer", !"air.buffer_size", i32 32, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !53, !"air.arg_type_size", i32 32, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"Light", !"air.arg_name", !"l"}
!68 = !{i32 6, !"air.texture", !"air.location_index", i32 6, i32 1, !"air.read", !"air.arg_type_name", !"texture2d_array<uint, read>", !"air.arg_name", !"ta"}
!69 = !{i32 7, !"air.texture", !"air.location_index", i32 10, i32 3, !"air.sample", !"air.arg_type_name", !"array<texture2d<float, sample>, 3>", !"air.arg_name", !"arr"}
!70 = !{i32 8, !"air.buffer", !"air.location_index", i32 9, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"unused", !"air.arg_unused"}
!71 = !{!62, !63, !64, !65, !66, !67, !68, !69, !70}
!72 = !{ptr @fs, !61, !71}
!73 = !{!"air.position", !"air.arg_type_name", !"float4"}
!74 = !{!73}
!75 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"p"}
!76 = !{ptr @is_on, !"bool", !"on"}
!77 = !{i32 1, !"air.function_constant", !76, !"air.vertex_input", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"float2", !"air.arg_name", !"q"}
!78 = !{i32 2, !"air.function_constant", !76, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 2, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"k"}
!79 = !{i32 3, !"air.texture", !"air.location_index", ptr @where, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!80 = !{!75, !77, !78, !79}
!81 = !{ptr @fv, !74, !80}
!82 = !{i32 0, !"air.indirect_buffer", !"air.buffer_size", i32 256, !"air.location_index", i32 2, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !83, !"air.arg_type_size", i32 256, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"Set", !"air.arg_name", !"g"}
!83 = !{i32 0, i32 8, i32 0, !"float", !"p", !"air.indirect_argument", !84, i32 8, i32 8, i32 0, !"texture2d<float, sample>", !"t", !"air.indirect_argument", !85, i32 16, i32 16, i32 0, !"array<texture2d<float, sample>, 2>", !"u", !"air.indirect_argument", !86, i32 32, i32 4, i32 0, !"float", !"k", !"air.indirect_argument", !87, !"air.struct_type_info", !88, i32 48, i32 32, i32 0, !"Near", !"near", !"air.indirect_argument", i32 11, i32 80, i32 8, i32 0, !"sampler", !"s", !"air.indirect_argument", !91, i32 88, i32 8, i32 0, !"float4", !"q", !"air.indirect_argument", !92, !"air.struct_type_info", !88, i32 96, i32 32, i32 2, !"Near", !"many", !"air.indirect_argument", i32 15, !"air.struct_type_info", !93, i32 160, i32 16, i32 2, !"Cell", !"cells", !"air.indirect_argument", i32 19, i32 192, i32 4, i32 3, !"float", !"w", !"air.indirect_argument", !96, i32 208, i32 8, i32 0, !"Arg", !"deeper", !"air.indirect_argument", !97, i32 216, i32 4, i32 0, !"half2", !"h", !"air.indirect_argument", !101, i32 224, i32 8, i32 2, !"float", !"rows", !"air.indirect_argument", !102, i32 240, i32 16, i32 0, !"array<sampler, 2>", !"ss", !"air.indirect_argument", !103}
!84 = !{i32 0, !"air.buffer", !"air.location_index", i32 3, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"p"}
!85 = !{i32 1, !"air.texture", !"air.location_index", i32 5, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!86 = !{i32 2, !"air.texture", !"air.location_index", i32 6, i32 2, !"air.sample", !"air.arg_type_name", !"array<texture2d<float, sample>, 2>", !"air.arg_name", !"u"}
!87 = !{i32 3, !"air.indirect_constant", !"air.location_index", i32 10, i32 1, !"air.arg_type_name", !"float", !"air.arg_name", !"k"}
!88 = !{i32 0, i32 4, i32 0, !"float", !"a", !"air.indirect_argument", !89, i32 16, i32 16, i32 0, !"float4", !"b", !"air.indirect_argument", !90}
!89 = !{i32 0, !"air.indirect_constant", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float", !"air.arg_name", !"a"}
!90 = !{i32 1, !"air.indirect_constant", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"b"}
!91 = !{i32 5, !"air.sampler", !"air.location_index", i32 13, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!92 = !{i32 6, !"air.buffer", !"air.location_index", i32 14, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"q"}
!93 = !{i32 0, i32 8, i32 0, !"texture2d<float, sample>", !"t", !"air.indirect_argument", !94, i32 8, i32 4, i32 0, !"float", !"weight", !"air.indirect_argument", !95}
!94 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!95 = !{i32 1, !"air.indirect_constant", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"float", !"air.arg_name", !"weight"}
!96 = !{i32 9, !"air.indirect_constant", !"air.location_index", i32 23, i32 1, !"air.arg_type_name", !"float", !"air.arg_name", !"w"}
!97 = !{i32 10, !"air.indirect_buffer", !"air.location_index", i32 26, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !98, !"air.arg_type_size", i32 24, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"Arg", !"air.arg_name", !"deeper"}
!98 = !{i32 0, i32 8, i32 0, !"texture2d<float, sample>", !"t", !"air.indirect_argument", !94, i32 8, i32 8, i32 0, !"float", !"p", !"air.indirect_argument", !99, i32 16, i32 8, i32 0, !"sampler", !"s", !"air.indirect_argument", !100}
!99 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"p"}
!100 = !{i32 2, !"air.sampler", !"air.location_index", i32 2, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!101 = !{i32 11, !"air.indirect_constant", !"air.location_index", i32 27, i32 1, !"air.arg_type_name", !"half2", !"air.arg_name", !"h"}
!102 = !{i32 12, !"air.buffer", !"air.location_index", i32 28, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"rows"}
!103 = !{i32 13, !"air.sampler", !"air.location_index", i32 30, i32 2, !"air.arg_type_name", !"array<sampler, 2>", !"air.arg_name", !"ss"}
!104 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"o"}
!105 = !{!82, !104}
!106 = !{ptr @sets, !0, !105}
