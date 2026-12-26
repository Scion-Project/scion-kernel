; SPDX-License-Identifier: MIT-0
; ask.metal, compiled: made by mk-ask-air.sh on a Mac, not by hand.
source_filename = "ask.metal"
target datalayout = "e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256-v512:512:512-v1024:1024:1024-n8:16:32"
target triple = "air64-apple-ios18.0.0"

%"struct.metal::_atomic" = type { i32 }
%"struct.metal::_atomic.0" = type { float }
%"struct.metal::texture2d.4" = type { ptr addrspace(1) }
%struct.ask_corner = type { <4 x float>, <4 x float>, <4 x float> }

@__air_sampler_state = internal addrspace(2) constant [2 x i64] [i64 34901797601017929, i64 0], align 8
@__air_sampler_state.1 = internal addrspace(2) constant [2 x i64] [i64 34901797601023049, i64 0], align 8

define void @ask_store(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %1, i32 noundef %2) {
  %4 = zext i32 %2 to i64
  %5 = getelementptr inbounds i32, ptr addrspace(1) %0, i64 %4
  %6 = load i32, ptr addrspace(1) %5, align 4
  %7 = mul i32 %6, 16777619
  %8 = xor i32 %7, %2
  %9 = getelementptr inbounds i32, ptr addrspace(1) %1, i64 %4
  store i32 %8, ptr addrspace(1) %9, align 4
  ret void
}

define void @ask_where(ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %0, <3 x i32> noundef %1, <3 x i32> noundef %2, <3 x i32> noundef %3, <3 x i32> noundef %4, i32 noundef %5, <3 x i32> noundef %6, <3 x i32> noundef %7) {
  %9 = extractelement <3 x i32> %1, i64 0
  %10 = extractelement <3 x i32> %2, i64 0
  %11 = extractelement <3 x i32> %1, i64 1
  %12 = extractelement <3 x i32> %2, i64 1
  %13 = extractelement <3 x i32> %1, i64 2
  %14 = mul i32 %12, %13
  %15 = add i32 %14, %11
  %16 = mul i32 %15, %10
  %17 = add i32 %16, %9
  %18 = mul i32 %17, 10
  %19 = zext i32 %18 to i64
  %20 = getelementptr inbounds i32, ptr addrspace(1) %0, i64 %19
  %21 = extractelement <3 x i32> %3, i64 0
  store i32 %21, ptr addrspace(1) %20, align 4
  %22 = extractelement <3 x i32> %3, i64 1
  %23 = getelementptr inbounds i32, ptr addrspace(1) %20, i64 1
  store i32 %22, ptr addrspace(1) %23, align 4
  %24 = extractelement <3 x i32> %3, i64 2
  %25 = getelementptr inbounds i32, ptr addrspace(1) %20, i64 2
  store i32 %24, ptr addrspace(1) %25, align 4
  %26 = extractelement <3 x i32> %4, i64 0
  %27 = getelementptr inbounds i32, ptr addrspace(1) %20, i64 3
  store i32 %26, ptr addrspace(1) %27, align 4
  %28 = extractelement <3 x i32> %4, i64 1
  %29 = getelementptr inbounds i32, ptr addrspace(1) %20, i64 4
  store i32 %28, ptr addrspace(1) %29, align 4
  %30 = extractelement <3 x i32> %4, i64 2
  %31 = getelementptr inbounds i32, ptr addrspace(1) %20, i64 5
  store i32 %30, ptr addrspace(1) %31, align 4
  %32 = getelementptr inbounds i32, ptr addrspace(1) %20, i64 6
  store i32 %5, ptr addrspace(1) %32, align 4
  %33 = shl i32 %10, 16
  %34 = shl i32 %12, 8
  %35 = extractelement <3 x i32> %2, i64 2
  %36 = or i32 %34, %35
  %37 = or i32 %36, %33
  %38 = getelementptr inbounds i32, ptr addrspace(1) %20, i64 7
  store i32 %37, ptr addrspace(1) %38, align 4
  %39 = extractelement <3 x i32> %6, i64 0
  %40 = shl i32 %39, 16
  %41 = extractelement <3 x i32> %6, i64 1
  %42 = shl i32 %41, 8
  %43 = extractelement <3 x i32> %6, i64 2
  %44 = or i32 %42, %43
  %45 = or i32 %44, %40
  %46 = getelementptr inbounds i32, ptr addrspace(1) %20, i64 8
  store i32 %45, ptr addrspace(1) %46, align 4
  %47 = extractelement <3 x i32> %7, i64 0
  %48 = shl i32 %47, 16
  %49 = extractelement <3 x i32> %7, i64 1
  %50 = shl i32 %49, 8
  %51 = extractelement <3 x i32> %7, i64 2
  %52 = or i32 %50, %51
  %53 = or i32 %52, %48
  %54 = getelementptr inbounds i32, ptr addrspace(1) %20, i64 9
  store i32 %53, ptr addrspace(1) %54, align 4
  ret void
}

define void @ask_exact(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %1, i32 noundef %2) {
  %4 = zext i32 %2 to i64
  %5 = getelementptr inbounds <2 x float>, ptr addrspace(1) %0, i64 %4
  %6 = load <2 x float>, ptr addrspace(1) %5, align 8
  %7 = extractelement <2 x float> %6, i64 0
  %8 = extractelement <2 x float> %6, i64 1
  %9 = mul i32 %2, 12
  %10 = zext i32 %9 to i64
  %11 = getelementptr inbounds float, ptr addrspace(1) %1, i64 %10
  %12 = fadd float %7, %8
  store float %12, ptr addrspace(1) %11, align 4
  %13 = fsub float %7, %8
  %14 = getelementptr inbounds float, ptr addrspace(1) %11, i64 1
  store float %13, ptr addrspace(1) %14, align 4
  %15 = fmul float %7, %8
  %16 = getelementptr inbounds float, ptr addrspace(1) %11, i64 2
  store float %15, ptr addrspace(1) %16, align 4
  %17 = tail call float @air.fma.f32(float %7, float %8, float %7)
  %18 = getelementptr inbounds float, ptr addrspace(1) %11, i64 3
  store float %17, ptr addrspace(1) %18, align 4
  %19 = tail call float @air.fmin.f32(float %7, float %8)
  %20 = getelementptr inbounds float, ptr addrspace(1) %11, i64 4
  store float %19, ptr addrspace(1) %20, align 4
  %21 = tail call float @air.fmax.f32(float %7, float %8)
  %22 = getelementptr inbounds float, ptr addrspace(1) %11, i64 5
  store float %21, ptr addrspace(1) %22, align 4
  %23 = tail call float @air.saturate.f32(float %7)
  %24 = getelementptr inbounds float, ptr addrspace(1) %11, i64 6
  store float %23, ptr addrspace(1) %24, align 4
  %25 = tail call float @air.floor.f32(float %7)
  %26 = getelementptr inbounds float, ptr addrspace(1) %11, i64 7
  store float %25, ptr addrspace(1) %26, align 4
  %27 = tail call float @air.ceil.f32(float %7)
  %28 = getelementptr inbounds float, ptr addrspace(1) %11, i64 8
  store float %27, ptr addrspace(1) %28, align 4
  %29 = tail call float @air.rint.f32(float %7)
  %30 = getelementptr inbounds float, ptr addrspace(1) %11, i64 9
  store float %29, ptr addrspace(1) %30, align 4
  %31 = tail call float @air.fabs.f32(float %7)
  %32 = fcmp olt float %31, %8
  %33 = select i1 %32, float 1.000000e+00, float 0.000000e+00
  %34 = getelementptr inbounds float, ptr addrspace(1) %11, i64 10
  store float %33, ptr addrspace(1) %34, align 4
  %35 = fcmp oeq float %7, %8
  %36 = select i1 %35, float 1.000000e+00, float 0.000000e+00
  %37 = getelementptr inbounds float, ptr addrspace(1) %11, i64 11
  store float %36, ptr addrspace(1) %37, align 4
  ret void
}

define void @ask_close(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %1, i32 noundef %2) {
  %4 = zext i32 %2 to i64
  %5 = getelementptr inbounds <2 x float>, ptr addrspace(1) %0, i64 %4
  %6 = load <2 x float>, ptr addrspace(1) %5, align 8
  %7 = extractelement <2 x float> %6, i64 0
  %8 = extractelement <2 x float> %6, i64 1
  %9 = mul i32 %2, 12
  %10 = zext i32 %9 to i64
  %11 = getelementptr inbounds float, ptr addrspace(1) %1, i64 %10
  %12 = fdiv float %7, %8
  store float %12, ptr addrspace(1) %11, align 4
  %13 = fdiv float 1.000000e+00, %7
  %14 = getelementptr inbounds float, ptr addrspace(1) %11, i64 1
  store float %13, ptr addrspace(1) %14, align 4
  %15 = tail call float @air.sqrt.f32(float %7)
  %16 = getelementptr inbounds float, ptr addrspace(1) %11, i64 2
  store float %15, ptr addrspace(1) %16, align 4
  %17 = tail call float @air.rsqrt.f32(float %7)
  %18 = getelementptr inbounds float, ptr addrspace(1) %11, i64 3
  store float %17, ptr addrspace(1) %18, align 4
  %19 = tail call float @air.exp2.f32(float %8)
  %20 = getelementptr inbounds float, ptr addrspace(1) %11, i64 4
  store float %19, ptr addrspace(1) %20, align 4
  %21 = tail call float @air.log2.f32(float %7)
  %22 = getelementptr inbounds float, ptr addrspace(1) %11, i64 5
  store float %21, ptr addrspace(1) %22, align 4
  %23 = tail call float @air.pow.f32(float %7, float %8)
  %24 = getelementptr inbounds float, ptr addrspace(1) %11, i64 6
  store float %23, ptr addrspace(1) %24, align 4
  %25 = tail call float @air.sin.f32(float %8)
  %26 = getelementptr inbounds float, ptr addrspace(1) %11, i64 7
  store float %25, ptr addrspace(1) %26, align 4
  %27 = tail call float @air.cos.f32(float %8)
  %28 = getelementptr inbounds float, ptr addrspace(1) %11, i64 8
  store float %27, ptr addrspace(1) %28, align 4
  %29 = tail call float @air.atan2.f32(float %8, float %7)
  %30 = getelementptr inbounds float, ptr addrspace(1) %11, i64 9
  store float %29, ptr addrspace(1) %30, align 4
  %31 = tail call float @air.tanh.f32(float %8)
  %32 = getelementptr inbounds float, ptr addrspace(1) %11, i64 10
  store float %31, ptr addrspace(1) %32, align 4
  %33 = tail call float @air.exp.f32(float %8)
  %34 = getelementptr inbounds float, ptr addrspace(1) %11, i64 11
  store float %33, ptr addrspace(1) %34, align 4
  ret void
}

define void @ask_halves(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %1, i32 noundef %2) {
  %4 = zext i32 %2 to i64
  %5 = getelementptr inbounds <2 x float>, ptr addrspace(1) %0, i64 %4
  %6 = load <2 x float>, ptr addrspace(1) %5, align 8
  %7 = extractelement <2 x float> %6, i64 0
  %8 = fptrunc float %7 to half
  %9 = extractelement <2 x float> %6, i64 1
  %10 = fptrunc float %9 to half
  %11 = mul i32 %2, 12
  %12 = zext i32 %11 to i64
  %13 = getelementptr inbounds i32, ptr addrspace(1) %1, i64 %12
  %14 = bitcast half %8 to i16
  %15 = zext i16 %14 to i32
  store i32 %15, ptr addrspace(1) %13, align 4
  %16 = fadd half %8, %10
  %17 = bitcast half %16 to i16
  %18 = zext i16 %17 to i32
  %19 = getelementptr inbounds i32, ptr addrspace(1) %13, i64 1
  store i32 %18, ptr addrspace(1) %19, align 4
  %20 = fmul half %8, %10
  %21 = bitcast half %20 to i16
  %22 = zext i16 %21 to i32
  %23 = getelementptr inbounds i32, ptr addrspace(1) %13, i64 2
  store i32 %22, ptr addrspace(1) %23, align 4
  %24 = tail call half @air.fma.f16(half %8, half %10, half %8)
  %25 = bitcast half %24 to i16
  %26 = zext i16 %25 to i32
  %27 = getelementptr inbounds i32, ptr addrspace(1) %13, i64 3
  store i32 %26, ptr addrspace(1) %27, align 4
  %28 = tail call half @air.fmin.f16(half %8, half %10)
  %29 = bitcast half %28 to i16
  %30 = zext i16 %29 to i32
  %31 = getelementptr inbounds i32, ptr addrspace(1) %13, i64 4
  store i32 %30, ptr addrspace(1) %31, align 4
  %32 = tail call half @air.fmax.f16(half %8, half %10)
  %33 = bitcast half %32 to i16
  %34 = zext i16 %33 to i32
  %35 = getelementptr inbounds i32, ptr addrspace(1) %13, i64 5
  store i32 %34, ptr addrspace(1) %35, align 4
  %36 = tail call half @air.saturate.f16(half %8)
  %37 = bitcast half %36 to i16
  %38 = zext i16 %37 to i32
  %39 = getelementptr inbounds i32, ptr addrspace(1) %13, i64 6
  store i32 %38, ptr addrspace(1) %39, align 4
  %40 = fcmp olt half %8, %10
  %41 = zext i1 %40 to i32
  %42 = getelementptr inbounds i32, ptr addrspace(1) %13, i64 7
  store i32 %41, ptr addrspace(1) %42, align 4
  %43 = fpext half %8 to float
  %44 = getelementptr inbounds i32, ptr addrspace(1) %13, i64 8
  %45 = bitcast ptr addrspace(1) %44 to ptr addrspace(1)
  store float %43, ptr addrspace(1) %45, align 4
  %46 = tail call half @air.floor.f16(half %8)
  %47 = bitcast half %46 to i16
  %48 = zext i16 %47 to i32
  %49 = getelementptr inbounds i32, ptr addrspace(1) %13, i64 9
  store i32 %48, ptr addrspace(1) %49, align 4
  %50 = fsub half %8, %10
  %51 = bitcast half %50 to i16
  %52 = zext i16 %51 to i32
  %53 = getelementptr inbounds i32, ptr addrspace(1) %13, i64 10
  store i32 %52, ptr addrspace(1) %53, align 4
  %54 = tail call half @air.fabs.f16(half %8)
  %55 = bitcast half %54 to i16
  %56 = zext i16 %55 to i32
  %57 = getelementptr inbounds i32, ptr addrspace(1) %13, i64 11
  store i32 %56, ptr addrspace(1) %57, align 4
  ret void
}

define void @ask_converted(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %1, i32 noundef %2) {
  %4 = zext i32 %2 to i64
  %5 = getelementptr inbounds float, ptr addrspace(1) %0, i64 %4
  %6 = load float, ptr addrspace(1) %5, align 4
  %7 = bitcast float %6 to i32
  %8 = mul i32 %2, 12
  %9 = zext i32 %8 to i64
  %10 = getelementptr inbounds i32, ptr addrspace(1) %1, i64 %9
  %11 = tail call i32 @air.convert.s.i32.f.f32(float %6)
  store i32 %11, ptr addrspace(1) %10, align 4
  %12 = tail call i32 @air.convert.u.i32.f.f32(float %6)
  %13 = getelementptr inbounds i32, ptr addrspace(1) %10, i64 1
  store i32 %12, ptr addrspace(1) %13, align 4
  %14 = tail call i16 @air.convert.s.i16.f.f32(float %6)
  %15 = sext i16 %14 to i32
  %16 = getelementptr inbounds i32, ptr addrspace(1) %10, i64 2
  store i32 %15, ptr addrspace(1) %16, align 4
  %17 = tail call i16 @air.convert.u.i16.f.f32(float %6)
  %18 = zext i16 %17 to i32
  %19 = getelementptr inbounds i32, ptr addrspace(1) %10, i64 3
  store i32 %18, ptr addrspace(1) %19, align 4
  %20 = tail call i8 @air.convert.s.i8.f.f32(float %6)
  %21 = sext i8 %20 to i32
  %22 = getelementptr inbounds i32, ptr addrspace(1) %10, i64 4
  store i32 %21, ptr addrspace(1) %22, align 4
  %23 = tail call i8 @air.convert.u.i8.f.f32(float %6)
  %24 = zext i8 %23 to i32
  %25 = getelementptr inbounds i32, ptr addrspace(1) %10, i64 5
  store i32 %24, ptr addrspace(1) %25, align 4
  %26 = tail call float @air.convert.f.f32.u.i32(i32 %7)
  %27 = getelementptr inbounds i32, ptr addrspace(1) %10, i64 6
  %28 = bitcast ptr addrspace(1) %27 to ptr addrspace(1)
  store float %26, ptr addrspace(1) %28, align 4
  %29 = tail call float @air.convert.f.f32.s.i32(i32 %7)
  %30 = getelementptr inbounds i32, ptr addrspace(1) %10, i64 7
  %31 = bitcast ptr addrspace(1) %30 to ptr addrspace(1)
  store float %29, ptr addrspace(1) %31, align 4
  %32 = fneg float %6
  %33 = fmul float %6, 5.000000e-01
  %34 = insertelement <4 x float> <float poison, float poison, float poison, float 1.000000e+00>, float %6, i64 0
  %35 = insertelement <4 x float> %34, float %32, i64 1
  %36 = insertelement <4 x float> %35, float %33, i64 2
  %37 = tail call i32 @air.pack.unorm4x8.v4f32(<4 x float> %36)
  %38 = getelementptr inbounds i32, ptr addrspace(1) %10, i64 8
  store i32 %37, ptr addrspace(1) %38, align 4
  %39 = insertelement <2 x float> undef, float %6, i64 0
  %40 = insertelement <2 x float> %39, float %32, i64 1
  %41 = tail call i32 @air.pack.snorm2x16.v2f32(<2 x float> %40)
  %42 = getelementptr inbounds i32, ptr addrspace(1) %10, i64 9
  store i32 %41, ptr addrspace(1) %42, align 4
  %43 = tail call <4 x float> @air.unpack.unorm4x8.v4f32(i32 %7)
  %44 = bitcast <4 x float> %43 to <4 x i32>
  %45 = extractelement <4 x i32> %44, i64 1
  %46 = getelementptr inbounds i32, ptr addrspace(1) %10, i64 10
  store i32 %45, ptr addrspace(1) %46, align 4
  %47 = fptrunc float %6 to half
  %48 = insertelement <2 x half> undef, half %47, i64 0
  %49 = fmul float %6, 2.500000e-01
  %50 = fptrunc float %49 to half
  %51 = insertelement <2 x half> %48, half %50, i64 1
  %52 = tail call i32 @air.pack.unorm2x16.v2f16(<2 x half> %51)
  %53 = getelementptr inbounds i32, ptr addrspace(1) %10, i64 11
  store i32 %52, ptr addrspace(1) %53, align 4
  ret void
}

declare i32 @air.convert.s.i32.f.f32(float)

declare i32 @air.convert.u.i32.f.f32(float)

declare i16 @air.convert.s.i16.f.f32(float)

declare i16 @air.convert.u.i16.f.f32(float)

declare i8 @air.convert.s.i8.f.f32(float)

declare i8 @air.convert.u.i8.f.f32(float)

declare float @air.convert.f.f32.u.i32(i32)

declare float @air.convert.f.f32.s.i32(i32)

define void @ask_whole(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %1, i32 noundef %2) {
  %4 = zext i32 %2 to i64
  %5 = getelementptr inbounds <2 x i32>, ptr addrspace(1) %0, i64 %4
  %6 = load <2 x i32>, ptr addrspace(1) %5, align 8
  %7 = extractelement <2 x i32> %6, i64 0
  %8 = extractelement <2 x i32> %6, i64 1
  %9 = zext i32 %7 to i64
  %10 = zext i32 %8 to i64
  %11 = mul nuw i64 %9, %10
  %12 = add nuw i64 %11, %9
  %13 = shl i32 %2, 4
  %14 = zext i32 %13 to i64
  %15 = getelementptr inbounds i32, ptr addrspace(1) %1, i64 %14
  %16 = or i32 %8, 1
  %17 = udiv i32 %7, %16
  store i32 %17, ptr addrspace(1) %15, align 4
  %18 = urem i32 %7, %16
  %19 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 1
  store i32 %18, ptr addrspace(1) %19, align 4
  %20 = sdiv i32 %7, %16
  %21 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 2
  store i32 %20, ptr addrspace(1) %21, align 4
  %22 = srem i32 %7, %16
  %23 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 3
  store i32 %22, ptr addrspace(1) %23, align 4
  %24 = tail call i32 @air.mul_hi.u.i32(i32 %7, i32 %8)
  %25 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 4
  store i32 %24, ptr addrspace(1) %25, align 4
  %26 = tail call i32 @air.mul_hi.s.i32(i32 %7, i32 %8)
  %27 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 5
  store i32 %26, ptr addrspace(1) %27, align 4
  %28 = trunc i64 %12 to i32
  %29 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 6
  store i32 %28, ptr addrspace(1) %29, align 4
  %30 = lshr i64 %12, 32
  %31 = trunc i64 %30 to i32
  %32 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 7
  store i32 %31, ptr addrspace(1) %32, align 4
  %33 = tail call i32 @air.clz.i32(i32 %7, i1 false)
  %34 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 8
  store i32 %33, ptr addrspace(1) %34, align 4
  %35 = tail call i32 @air.popcount.i32(i32 %7)
  %36 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 9
  store i32 %35, ptr addrspace(1) %36, align 4
  %37 = tail call i32 @air.reverse_bits.i32(i32 %7)
  %38 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 10
  store i32 %37, ptr addrspace(1) %38, align 4
  %39 = and i32 %8, 15
  %40 = tail call i32 @air.extract_bits.u.i32(i32 %7, i32 %39, i32 9)
  %41 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 11
  store i32 %40, ptr addrspace(1) %41, align 4
  %42 = tail call i32 @air.insert_bits.u.i32(i32 %7, i32 %8, i32 5, i32 11)
  %43 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 12
  store i32 %42, ptr addrspace(1) %43, align 4
  %44 = and i32 %8, 31
  %45 = shl i32 %7, %44
  %46 = lshr i32 %7, %44
  %47 = xor i32 %45, %46
  %48 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 13
  store i32 %47, ptr addrspace(1) %48, align 4
  %49 = ashr i32 %7, %44
  %50 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 14
  store i32 %49, ptr addrspace(1) %50, align 4
  %51 = tail call i32 @air.add_sat.u.i32(i32 %7, i32 %8)
  %52 = tail call i32 @air.min.s.i32(i32 %7, i32 %8)
  %53 = xor i32 %52, %51
  %54 = tail call i32 @air.max.u.i32(i32 %7, i32 %8)
  %55 = xor i32 %53, %54
  %56 = getelementptr inbounds i32, ptr addrspace(1) %15, i64 15
  store i32 %55, ptr addrspace(1) %56, align 4
  ret void
}

define void @ask_bytes(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %1, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %2, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %3, i32 noundef %4) {
  %6 = zext i32 %4 to i64
  %7 = getelementptr inbounds [3 x float], ptr addrspace(1) %0, i64 %6, i64 0
  %8 = load float, ptr addrspace(1) %7, align 4
  %9 = getelementptr inbounds [3 x float], ptr addrspace(1) %0, i64 %6, i64 1
  %10 = load float, ptr addrspace(1) %9, align 4
  %11 = getelementptr inbounds [3 x float], ptr addrspace(1) %0, i64 %6, i64 2
  %12 = load float, ptr addrspace(1) %11, align 4
  %13 = tail call i8 @air.convert.u.i8.f.f32(float %8)
  %14 = getelementptr inbounds i8, ptr addrspace(1) %1, i64 %6
  store i8 %13, ptr addrspace(1) %14, align 1
  %15 = tail call i16 @air.convert.u.i16.f.f32(float %10)
  %16 = getelementptr inbounds i16, ptr addrspace(1) %2, i64 %6
  store i16 %15, ptr addrspace(1) %16, align 2
  %17 = tail call float @llvm.fmuladd.f32(float %10, float %12, float %8)
  %18 = getelementptr inbounds float, ptr addrspace(1) %3, i64 %6
  store float %17, ptr addrspace(1) %18, align 4
  ret void
}

declare float @llvm.fmuladd.f32(float, float, float)

define void @ask_askew(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %1, i32 noundef %2) {
  %4 = zext i32 %2 to i64
  %5 = getelementptr inbounds i8, ptr addrspace(1) %0, i64 %4
  %6 = bitcast ptr addrspace(1) %5 to ptr addrspace(1)
  %7 = load i32, ptr addrspace(1) %6, align 4
  %8 = getelementptr inbounds i32, ptr addrspace(1) %1, i64 %4
  store i32 %7, ptr addrspace(1) %8, align 4
  ret void
}

define void @ask_scratch(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %1, i32 noundef %2) {
  %4 = alloca [64 x i32], align 4
  %5 = bitcast ptr %4 to ptr
  br label %11

6:                                                ; preds = %11
  %7 = and i32 %2, 255
  %8 = zext i32 %7 to i64
  %9 = getelementptr inbounds i32, ptr addrspace(1) %0, i64 %8
  %10 = load i32, ptr addrspace(1) %9, align 4
  br label %26

11:                                               ; preds = %11, %3
  %12 = phi i32 [ 0, %3 ], [ %21, %11 ]
  %13 = add i32 %12, %2
  %14 = and i32 %13, 255
  %15 = zext i32 %14 to i64
  %16 = getelementptr inbounds i32, ptr addrspace(1) %0, i64 %15
  %17 = load i32, ptr addrspace(1) %16, align 4
  %18 = add i32 %17, %12
  %19 = zext i32 %12 to i64
  %20 = getelementptr inbounds [64 x i32], ptr %4, i64 0, i64 %19
  store i32 %18, ptr %20, align 4
  %21 = add nuw nsw i32 %12, 1
  %22 = icmp eq i32 %21, 64
  br i1 %22, label %6, label %11

23:                                               ; preds = %26
  %24 = zext i32 %2 to i64
  %25 = getelementptr inbounds i32, ptr addrspace(1) %1, i64 %24
  store i32 %36, ptr addrspace(1) %25, align 4
  ret void

26:                                               ; preds = %26, %6
  %27 = phi i32 [ 0, %6 ], [ %37, %26 ]
  %28 = phi i32 [ 0, %6 ], [ %36, %26 ]
  %29 = mul i32 %28, 31
  %30 = mul nuw nsw i32 %27, 7
  %31 = add i32 %30, %10
  %32 = and i32 %31, 63
  %33 = zext i32 %32 to i64
  %34 = getelementptr inbounds [64 x i32], ptr %4, i64 0, i64 %33
  %35 = load i32, ptr %34, align 4
  %36 = add i32 %29, %35
  %37 = add nuw nsw i32 %27, 1
  %38 = icmp eq i32 %37, 64
  br i1 %38, label %23, label %26
}

define void @ask_atomics(ptr addrspace(1) noundef "air-buffer-no-alias" %0, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %1, ptr addrspace(1) noundef "air-buffer-no-alias" %2, i32 noundef %3) {
  %5 = and i32 %3, 255
  %6 = zext i32 %5 to i64
  %7 = getelementptr inbounds i32, ptr addrspace(1) %1, i64 %6
  %8 = load i32, ptr addrspace(1) %7, align 4
  %9 = getelementptr inbounds %"struct.metal::_atomic", ptr addrspace(1) %0, i64 0, i32 0
  %10 = tail call i32 @air.atomic.global.add.u.i32(ptr addrspace(1) %9, i32 %8, i32 0, i32 2, i1 true)
  %11 = load i32, ptr addrspace(1) %7, align 4
  %12 = getelementptr inbounds %"struct.metal::_atomic", ptr addrspace(1) %0, i64 1, i32 0
  %13 = tail call i32 @air.atomic.global.max.u.i32(ptr addrspace(1) %12, i32 %11, i32 0, i32 2, i1 true)
  %14 = load i32, ptr addrspace(1) %7, align 4
  %15 = getelementptr inbounds %"struct.metal::_atomic", ptr addrspace(1) %0, i64 2, i32 0
  %16 = tail call i32 @air.atomic.global.min.u.i32(ptr addrspace(1) %15, i32 %14, i32 0, i32 2, i1 true)
  %17 = load i32, ptr addrspace(1) %7, align 4
  %18 = add i32 %17, %3
  %19 = getelementptr inbounds %"struct.metal::_atomic", ptr addrspace(1) %0, i64 3, i32 0
  %20 = tail call i32 @air.atomic.global.xor.u.i32(ptr addrspace(1) %19, i32 %18, i32 0, i32 2, i1 true)
  %21 = lshr i32 %3, 5
  %22 = add nuw nsw i32 %21, 4
  %23 = zext i32 %22 to i64
  %24 = and i32 %3, 31
  %25 = shl nuw i32 1, %24
  %26 = getelementptr inbounds %"struct.metal::_atomic", ptr addrspace(1) %0, i64 %23, i32 0
  %27 = tail call i32 @air.atomic.global.or.u.i32(ptr addrspace(1) %26, i32 %25, i32 0, i32 2, i1 true)
  %28 = getelementptr inbounds %"struct.metal::_atomic.0", ptr addrspace(1) %2, i64 0, i32 0
  %29 = tail call float @air.atomic.global.add.f32(ptr addrspace(1) %28, float 5.000000e-01, i32 0, i32 2, i1 true)
  ret void
}

define void @ask_meets(ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %0, ptr addrspace(3) noundef "air-buffer-no-alias" %1, <2 x i32> noundef %2, <2 x i32> noundef %3, i32 noundef %4, <2 x i32> noundef %5) {
  %7 = extractelement <2 x i32> %2, i64 0
  %8 = extractelement <2 x i32> %3, i64 0
  %9 = extractelement <2 x i32> %2, i64 1
  %10 = mul i32 %8, %9
  %11 = add i32 %10, %7
  %12 = extractelement <2 x i32> %5, i64 0
  %13 = extractelement <2 x i32> %5, i64 1
  %14 = mul i32 %12, %13
  %15 = mul i32 %11, 3
  %16 = add i32 %15, 1
  %17 = zext i32 %4 to i64
  %18 = getelementptr inbounds i32, ptr addrspace(3) %1, i64 %17
  store i32 %16, ptr addrspace(3) %18, align 4
  tail call void @air.wg.barrier(i32 2, i32 1)
  %19 = add i32 %4, 1
  %20 = urem i32 %19, %14
  %21 = zext i32 %20 to i64
  %22 = getelementptr inbounds i32, ptr addrspace(3) %1, i64 %21
  %23 = load i32, ptr addrspace(3) %22, align 4
  tail call void @air.wg.barrier(i32 2, i32 1)
  %24 = xor i32 %23, 1515870810
  store i32 %24, ptr addrspace(3) %18, align 4
  tail call void @air.wg.barrier(i32 2, i32 1)
  %25 = add i32 %4, -1
  %26 = add i32 %25, %14
  %27 = urem i32 %26, %14
  %28 = zext i32 %27 to i64
  %29 = getelementptr inbounds i32, ptr addrspace(3) %1, i64 %28
  %30 = load i32, ptr addrspace(3) %29, align 4
  %31 = zext i32 %11 to i64
  %32 = getelementptr inbounds i32, ptr addrspace(1) %0, i64 %31
  store i32 %30, ptr addrspace(1) %32, align 4
  ret void
}

define void @ask_together(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %1, i32 noundef %2, i16 noundef %3, i16 noundef %4) {
  %6 = zext i32 %2 to i64
  %7 = getelementptr inbounds i32, ptr addrspace(1) %0, i64 %6
  %8 = load i32, ptr addrspace(1) %7, align 4
  %9 = mul i32 %2, 10
  %10 = zext i32 %9 to i64
  %11 = getelementptr inbounds i32, ptr addrspace(1) %1, i64 %10
  %12 = zext i16 %3 to i32
  store i32 %12, ptr addrspace(1) %11, align 4
  %13 = zext i16 %4 to i32
  %14 = getelementptr inbounds i32, ptr addrspace(1) %11, i64 1
  store i32 %13, ptr addrspace(1) %14, align 4
  %15 = and i32 %8, 65535
  %16 = tail call i32 @air.simd_sum.u.i32(i32 %15)
  %17 = getelementptr inbounds i32, ptr addrspace(1) %11, i64 2
  store i32 %16, ptr addrspace(1) %17, align 4
  %18 = tail call i32 @air.simd_prefix_exclusive_sum.u.i32(i32 %15)
  %19 = getelementptr inbounds i32, ptr addrspace(1) %11, i64 3
  store i32 %18, ptr addrspace(1) %19, align 4
  %20 = tail call i32 @air.simd_max.u.i32(i32 %8)
  %21 = getelementptr inbounds i32, ptr addrspace(1) %11, i64 4
  store i32 %20, ptr addrspace(1) %21, align 4
  %22 = freeze i32 %8
  %23 = tail call i32 @air.simd_broadcast_first.u.i32(i32 %22)
  %24 = getelementptr inbounds i32, ptr addrspace(1) %11, i64 5
  store i32 %23, ptr addrspace(1) %24, align 4
  %25 = xor i16 %3, 5
  %26 = tail call i32 @air.simd_shuffle.u.i32(i32 %22, i16 %25)
  %27 = getelementptr inbounds i32, ptr addrspace(1) %11, i64 6
  store i32 %26, ptr addrspace(1) %27, align 4
  %28 = and i32 %22, 1
  %29 = icmp ne i32 %28, 0
  %30 = tail call i64 @air.simd_ballot.i64(i1 %29)
  %31 = trunc i64 %30 to i32
  %32 = getelementptr inbounds i32, ptr addrspace(1) %11, i64 7
  store i32 %31, ptr addrspace(1) %32, align 4
  %33 = and i32 %22, 255
  %34 = tail call i32 @air.simd_or.u.i32(i32 %33)
  %35 = getelementptr inbounds i32, ptr addrspace(1) %11, i64 8
  store i32 %34, ptr addrspace(1) %35, align 4
  %36 = tail call float @air.convert.f.f32.u.i32(i32 %15)
  %37 = tail call float @air.simd_min.f32(float %36)
  %38 = getelementptr inbounds i32, ptr addrspace(1) %11, i64 9
  %39 = bitcast ptr addrspace(1) %38 to ptr addrspace(1)
  store float %37, ptr addrspace(1) %39, align 4
  ret void
}

define void @ask_apart(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %1, i32 noundef %2) {
  %4 = zext i32 %2 to i64
  %5 = getelementptr inbounds i32, ptr addrspace(1) %0, i64 %4
  %6 = load i32, ptr addrspace(1) %5, align 4
  %7 = and i32 %6, 1
  %8 = icmp eq i32 %7, 0
  br i1 %8, label %9, label %13

9:                                                ; preds = %3
  %10 = lshr i32 %6, 1
  %11 = and i32 %10, 7
  %12 = mul nuw nsw i32 %11, 100
  br label %15

13:                                               ; preds = %3
  %14 = tail call i32 @air.simd_sum.u.i32(i32 1)
  br label %15

15:                                               ; preds = %13, %9
  %16 = phi i32 [ %14, %13 ], [ %12, %9 ]
  %17 = getelementptr inbounds i32, ptr addrspace(1) %1, i64 %4
  store i32 %16, ptr addrspace(1) %17, align 4
  ret void
}

define void @ask_texels(ptr addrspace(1) %0, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %1, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %2, i32 noundef %3) {
  %5 = zext i32 %3 to i64
  %6 = getelementptr inbounds <4 x i32>, ptr addrspace(1) %1, i64 %5
  %7 = load <4 x i32>, ptr addrspace(1) %6, align 16
  %8 = shufflevector <4 x i32> %7, <4 x i32> poison, <2 x i32> <i32 0, i32 1>
  %9 = extractelement <4 x i32> %7, i64 2
  %10 = tail call { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1) readonly %0, <2 x i32> %8, i32 %9, i32 1)
  %11 = extractvalue { <4 x float>, i8 } %10, 0
  %12 = getelementptr inbounds <4 x float>, ptr addrspace(1) %2, i64 %5
  store <4 x float> %11, ptr addrspace(1) %12, align 16
  ret void
}

define void @ask_layers(ptr addrspace(1) %0, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %1, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %2, i32 noundef %3) {
  %5 = zext i32 %3 to i64
  %6 = getelementptr inbounds <4 x i32>, ptr addrspace(1) %1, i64 %5
  %7 = load <4 x i32>, ptr addrspace(1) %6, align 16
  %8 = shufflevector <4 x i32> %7, <4 x i32> poison, <2 x i32> <i32 0, i32 1>
  %9 = extractelement <4 x i32> %7, i64 3
  %10 = extractelement <4 x i32> %7, i64 2
  %11 = tail call { <4 x float>, i8 } @air.read_texture_2d_array.v4f32(ptr addrspace(1) readonly %0, <2 x i32> %8, i32 %9, i32 %10, i32 0)
  %12 = extractvalue { <4 x float>, i8 } %11, 0
  %13 = shl i32 %3, 1
  %14 = zext i32 %13 to i64
  %15 = getelementptr inbounds <4 x float>, ptr addrspace(1) %2, i64 %14
  store <4 x float> %12, ptr addrspace(1) %15, align 16
  %16 = tail call <2 x float> @air.convert.f.v2f32.u.v2i32(<2 x i32> %8)
  %17 = fadd <2 x float> %16, splat (float 5.000000e-01)
  %18 = fmul <2 x float> %17, splat (float 1.250000e-01)
  %19 = tail call { <4 x float>, i8 } @air.sample_texture_2d_array.v4f32(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly @__air_sampler_state, <2 x float> %18, i32 %9, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %20 = extractvalue { <4 x float>, i8 } %19, 0
  %21 = or i32 %13, 1
  %22 = zext i32 %21 to i64
  %23 = getelementptr inbounds <4 x float>, ptr addrspace(1) %2, i64 %22
  store <4 x float> %20, ptr addrspace(1) %23, align 16
  ret void
}

declare <2 x float> @air.convert.f.v2f32.u.v2i32(<2 x i32>)

define void @ask_samples(ptr addrspace(1) %0, ptr addrspace(2) readonly %1, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %2, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %3, i32 noundef %4) {
  %6 = zext i32 %4 to i64
  %7 = getelementptr inbounds <4 x float>, ptr addrspace(1) %2, i64 %6
  %8 = load <4 x float>, ptr addrspace(1) %7, align 16
  %9 = shufflevector <4 x float> %8, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %10 = extractelement <4 x float> %8, i64 2
  %11 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly %1, <2 x float> %9, i1 true, <2 x i32> zeroinitializer, i1 true, float %10, float 0.000000e+00, i32 0)
  %12 = extractvalue { <4 x float>, i8 } %11, 0
  %13 = getelementptr inbounds <4 x float>, ptr addrspace(1) %3, i64 %6
  store <4 x float> %12, ptr addrspace(1) %13, align 16
  ret void
}

define void @ask_slanted(ptr addrspace(1) %0, ptr addrspace(2) readonly %1, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %2, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %3, i32 noundef %4) {
  %6 = zext i32 %4 to i64
  %7 = getelementptr inbounds <4 x float>, ptr addrspace(1) %2, i64 %6
  %8 = load <4 x float>, ptr addrspace(1) %7, align 16
  %9 = shufflevector <4 x float> %8, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %10 = shufflevector <4 x float> %8, <4 x float> poison, <2 x i32> <i32 2, i32 3>
  %11 = tail call { <4 x float>, i8 } @air.sample_texture_2d_grad.v4f32(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly %1, <2 x float> splat (float 5.000000e-01), <2 x float> %9, <2 x float> %10, float 0.000000e+00, i1 true, <2 x i32> zeroinitializer, i32 0)
  %12 = extractvalue { <4 x float>, i8 } %11, 0
  %13 = getelementptr inbounds <4 x float>, ptr addrspace(1) %3, i64 %6
  store <4 x float> %12, ptr addrspace(1) %13, align 16
  ret void
}

define void @ask_sides(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly %1, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %2, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %3, i32 noundef %4) {
  %6 = zext i32 %4 to i64
  %7 = getelementptr inbounds <4 x float>, ptr addrspace(1) %2, i64 %6
  %8 = load <4 x float>, ptr addrspace(1) %7, align 16
  %9 = shufflevector <4 x float> %8, <4 x float> poison, <3 x i32> <i32 0, i32 1, i32 2>
  %10 = tail call { <4 x float>, i8 } @air.sample_texture_cube.v4f32(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly %1, <3 x float> %9, i1 true, float 0.000000e+00, float 0.000000e+00, i32 0)
  %11 = extractvalue { <4 x float>, i8 } %10, 0
  %12 = getelementptr inbounds <4 x float>, ptr addrspace(1) %3, i64 %6
  store <4 x float> %11, ptr addrspace(1) %12, align 16
  ret void
}

define void @ask_side_texels(ptr addrspace(1) %0, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %1, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %2, i32 noundef %3) {
  %5 = zext i32 %3 to i64
  %6 = getelementptr inbounds <4 x i32>, ptr addrspace(1) %1, i64 %5
  %7 = load <4 x i32>, ptr addrspace(1) %6, align 16
  %8 = shufflevector <4 x i32> %7, <4 x i32> poison, <2 x i32> <i32 0, i32 1>
  %9 = extractelement <4 x i32> %7, i64 2
  %10 = tail call { <4 x float>, i8 } @air.read_texture_cube.v4f32(ptr addrspace(1) readonly %0, <2 x i32> %8, i32 %9, i32 0, i32 1)
  %11 = extractvalue { <4 x float>, i8 } %10, 0
  %12 = getelementptr inbounds <4 x float>, ptr addrspace(1) %2, i64 %5
  store <4 x float> %11, ptr addrspace(1) %12, align 16
  ret void
}

define void @ask_sides_written(ptr addrspace(1) %0, <3 x i32> noundef %1) {
  %3 = tail call <3 x float> @air.convert.f.v3f32.u.v3i32(<3 x i32> %1)
  %4 = fmul <3 x float> %3, splat (float 1.600000e+01)
  %5 = fdiv <3 x float> %4, splat (float 2.550000e+02)
  %6 = shufflevector <3 x float> %5, <3 x float> poison, <4 x i32> <i32 0, i32 1, i32 2, i32 poison>
  %7 = insertelement <4 x float> %6, float 1.000000e+00, i64 3
  %8 = shufflevector <3 x i32> %1, <3 x i32> poison, <2 x i32> <i32 0, i32 1>
  %9 = extractelement <3 x i32> %1, i64 2
  tail call void @air.write_texture_cube.v4f32(ptr addrspace(1) %0, <2 x i32> %8, i32 %9, <4 x float> %7, i32 0, i32 2)
  ret void
}

declare <3 x float> @air.convert.f.v3f32.u.v3i32(<3 x i32>)

define void @ask_deep(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly %1, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %2, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %3, i32 noundef %4) {
  %6 = zext i32 %4 to i64
  %7 = getelementptr inbounds <4 x float>, ptr addrspace(1) %2, i64 %6
  %8 = load <4 x float>, ptr addrspace(1) %7, align 16
  %9 = shufflevector <4 x float> %8, <4 x float> poison, <3 x i32> <i32 0, i32 1, i32 2>
  %10 = tail call { <4 x float>, i8 } @air.sample_texture_3d.v4f32(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly %1, <3 x float> %9, i1 true, <3 x i32> zeroinitializer, i1 true, float 0.000000e+00, float 0.000000e+00, i32 0)
  %11 = extractvalue { <4 x float>, i8 } %10, 0
  %12 = getelementptr inbounds <4 x float>, ptr addrspace(1) %3, i64 %6
  store <4 x float> %11, ptr addrspace(1) %12, align 16
  ret void
}

define void @ask_shadows(ptr addrspace(1) %0, ptr addrspace(2) readonly %1, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %2, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %3, i32 noundef %4) {
  %6 = zext i32 %4 to i64
  %7 = getelementptr inbounds <4 x float>, ptr addrspace(1) %2, i64 %6
  %8 = load <4 x float>, ptr addrspace(1) %7, align 16
  %9 = shufflevector <4 x float> %8, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %10 = extractelement <4 x float> %8, i64 2
  %11 = tail call { float, i8 } @air.sample_compare_depth_2d.f32(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly %1, i32 1, <2 x float> %9, float %10, i1 true, <2 x i32> zeroinitializer, i1 true, float 0.000000e+00, float 0.000000e+00, i32 0)
  %12 = extractvalue { float, i8 } %11, 0
  %13 = tail call { float, i8 } @air.sample_depth_2d.f32(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly %1, i32 1, <2 x float> %9, i1 true, <2 x i32> zeroinitializer, i1 true, float 0.000000e+00, float 0.000000e+00, i32 0)
  %14 = extractvalue { float, i8 } %13, 0
  %15 = insertelement <4 x float> <float poison, float poison, float 0.000000e+00, float 1.000000e+00>, float %12, i64 0
  %16 = insertelement <4 x float> %15, float %14, i64 1
  %17 = getelementptr inbounds <4 x float>, ptr addrspace(1) %3, i64 %6
  store <4 x float> %16, ptr addrspace(1) %17, align 16
  ret void
}

define void @ask_gathers(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly %1, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %2, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %3, i32 noundef %4) {
  %6 = zext i32 %4 to i64
  %7 = getelementptr inbounds <4 x float>, ptr addrspace(1) %2, i64 %6
  %8 = load <4 x float>, ptr addrspace(1) %7, align 16
  %9 = shufflevector <4 x float> %8, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %10 = tail call { <4 x float>, i8 } @air.gather_texture_2d.v4f32(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly %1, <2 x float> %9, i1 true, <2 x i32> zeroinitializer, i32 1, i32 0)
  %11 = extractvalue { <4 x float>, i8 } %10, 0
  %12 = getelementptr inbounds <4 x float>, ptr addrspace(1) %3, i64 %6
  store <4 x float> %11, ptr addrspace(1) %12, align 16
  ret void
}

define void @ask_chosen(ptr readonly byval([4 x ptr addrspace(1)]) %0, ptr addrspace(2) readonly %1, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %2, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %3, i32 noundef %4) {
  %6 = zext i32 %4 to i64
  %7 = getelementptr inbounds i32, ptr addrspace(1) %2, i64 %6
  %8 = load i32, ptr addrspace(1) %7, align 4
  %9 = and i32 %8, 3
  %10 = zext i32 %9 to i64
  %11 = bitcast ptr %0 to ptr
  %12 = getelementptr inbounds [4 x %"struct.metal::texture2d.4"], ptr %11, i64 0, i64 %10, i32 0
  %13 = load ptr addrspace(1), ptr %12, align 8
  %14 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) readonly %13, ptr addrspace(2) readonly %1, <2 x float> splat (float 5.000000e-01), i1 true, <2 x i32> zeroinitializer, i1 true, float 0.000000e+00, float 0.000000e+00, i32 0)
  %15 = extractvalue { <4 x float>, i8 } %14, 0
  %16 = getelementptr inbounds <4 x float>, ptr addrspace(1) %3, i64 %6
  store <4 x float> %15, ptr addrspace(1) %16, align 16
  ret void
}

define void @ask_cubic(ptr addrspace(1) readonly %0, ptr addrspace(1) noundef readonly "air-buffer-no-alias" %1, ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %2, i32 noundef %3) {
  %5 = zext i32 %3 to i64
  %6 = getelementptr inbounds <4 x float>, ptr addrspace(1) %1, i64 %5
  %7 = load <4 x float>, ptr addrspace(1) %6, align 16
  %8 = shufflevector <4 x float> %7, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %9 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) readonly %0, ptr addrspace(2) readonly @__air_sampler_state.1, <2 x float> %8, i1 true, <2 x i32> zeroinitializer, i1 true, float 0.000000e+00, float 0.000000e+00, i32 0)
  %10 = extractvalue { <4 x float>, i8 } %9, 0
  %11 = getelementptr inbounds <4 x float>, ptr addrspace(1) %2, i64 %5
  store <4 x float> %10, ptr addrspace(1) %11, align 16
  ret void
}

define void @ask_written(ptr addrspace(1) %0, <2 x i32> noundef %1) {
  %3 = extractelement <2 x i32> %1, i64 0
  %4 = tail call float @air.convert.f.f32.u.i32(i32 %3)
  %5 = fdiv float %4, 6.300000e+01
  %6 = insertelement <4 x float> undef, float %5, i64 0
  %7 = extractelement <2 x i32> %1, i64 1
  %8 = tail call float @air.convert.f.f32.u.i32(i32 %7)
  %9 = fdiv float %8, 3.100000e+01
  %10 = insertelement <4 x float> %6, float %9, i64 1
  %11 = xor i32 %3, %7
  %12 = tail call float @air.convert.f.f32.u.i32(i32 %11)
  %13 = fdiv float %12, 6.300000e+01
  %14 = insertelement <4 x float> %10, float %13, i64 2
  %15 = add i32 %3, %7
  %16 = and i32 %15, 3
  %17 = tail call float @air.convert.f.f32.u.i32(i32 %16)
  %18 = fdiv float %17, 3.000000e+00
  %19 = insertelement <4 x float> %14, float %18, i64 3
  tail call void @air.write_texture_2d.v4f32(ptr addrspace(1) %0, <2 x i32> %1, <4 x float> %19, i32 0, i32 2)
  ret void
}

define <{ <4 x float>, <4 x float>, <2 x float>, i32 }> @ask_corners(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, ptr addrspace(2) noundef readonly align 16 dereferenceable(16) "air-buffer-no-alias" %1, i32 noundef %2, i32 noundef %3) {
  %5 = zext i32 %2 to i64
  %6 = getelementptr inbounds %struct.ask_corner, ptr addrspace(1) %0, i64 %5, i32 0
  %7 = load <4 x float>, ptr addrspace(1) %6, align 16
  %8 = load <4 x float>, ptr addrspace(2) %1, align 16
  %9 = shufflevector <4 x float> %8, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %10 = tail call float @air.convert.f.f32.u.i32(i32 %3)
  %11 = insertelement <2 x float> poison, float %10, i64 0
  %12 = shufflevector <2 x float> %11, <2 x float> poison, <2 x i32> zeroinitializer
  %13 = fmul <2 x float> %9, %12
  %14 = shufflevector <2 x float> %13, <2 x float> poison, <4 x i32> <i32 0, i32 1, i32 poison, i32 poison>
  %15 = shufflevector <4 x float> %14, <4 x float> <float poison, float poison, float 0.000000e+00, float 0.000000e+00>, <4 x i32> <i32 0, i32 1, i32 6, i32 7>
  %16 = fadd <4 x float> %7, %15
  %17 = getelementptr inbounds %struct.ask_corner, ptr addrspace(1) %0, i64 %5, i32 1
  %18 = load <4 x float>, ptr addrspace(1) %17, align 16
  %19 = getelementptr inbounds %struct.ask_corner, ptr addrspace(1) %0, i64 %5, i32 2
  %20 = load <4 x float>, ptr addrspace(1) %19, align 16
  %21 = shufflevector <4 x float> %20, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %22 = insertvalue <{ <4 x float>, <4 x float>, <2 x float>, i32 }> undef, <4 x float> %16, 0
  %23 = insertvalue <{ <4 x float>, <4 x float>, <2 x float>, i32 }> %22, <4 x float> %18, 1
  %24 = insertvalue <{ <4 x float>, <4 x float>, <2 x float>, i32 }> %23, <2 x float> %21, 2
  %25 = insertvalue <{ <4 x float>, <4 x float>, <2 x float>, i32 }> %24, i32 %3, 3
  ret <{ <4 x float>, <4 x float>, <2 x float>, i32 }> %25
}

define <{ <4 x float>, <4 x float>, float }> @ask_dots(ptr addrspace(1) noundef readonly "air-buffer-no-alias" %0, i32 noundef %1) {
  %3 = zext i32 %1 to i64
  %4 = getelementptr inbounds %struct.ask_corner, ptr addrspace(1) %0, i64 %3, i32 0
  %5 = load <4 x float>, ptr addrspace(1) %4, align 16
  %6 = getelementptr inbounds %struct.ask_corner, ptr addrspace(1) %0, i64 %3, i32 1
  %7 = load <4 x float>, ptr addrspace(1) %6, align 16
  %8 = getelementptr inbounds %struct.ask_corner, ptr addrspace(1) %0, i64 %3, i32 2
  %9 = load <4 x float>, ptr addrspace(1) %8, align 16
  %10 = extractelement <4 x float> %9, i64 2
  %11 = insertvalue <{ <4 x float>, <4 x float>, float }> undef, <4 x float> %5, 0
  %12 = insertvalue <{ <4 x float>, <4 x float>, float }> %11, <4 x float> %7, 1
  %13 = insertvalue <{ <4 x float>, <4 x float>, float }> %12, float %10, 2
  ret <{ <4 x float>, <4 x float>, float }> %13
}

define <{ <4 x float>, <4 x float>, <2 x float>, i32 }> @ask_mosaic(ptr addrspace(2) noundef readonly align 8 dereferenceable(8) "air-buffer-no-alias" %0, i32 noundef %1) {
  %3 = urem i32 %1, 6
  %4 = load <2 x i32>, ptr addrspace(2) %0, align 8
  switch i32 %3, label %5 [
    i32 4, label %8
    i32 1, label %8
  ]

5:                                                ; preds = %2
  %6 = icmp eq i32 %3, 5
  %7 = zext i1 %6 to i32
  br label %8

8:                                                ; preds = %5, %2, %2
  %9 = phi i32 [ 1, %2 ], [ %7, %5 ], [ 1, %2 ]
  %10 = and i32 %3, 6
  %11 = icmp eq i32 %10, 2
  %12 = icmp eq i32 %3, 5
  %13 = or i1 %12, %11
  %14 = zext i1 %13 to i32
  %15 = insertelement <2 x i32> undef, i32 %9, i64 0
  %16 = udiv i32 %1, 6
  %17 = extractelement <2 x i32> %4, i64 0
  %18 = urem i32 %16, %17
  %19 = insertelement <2 x i32> undef, i32 %18, i64 0
  %20 = udiv i32 %16, %17
  %21 = insertelement <2 x i32> %19, i32 %20, i64 1
  %22 = insertelement <2 x i32> %15, i32 %14, i64 1
  %23 = add nuw nsw <2 x i32> %21, %22
  %24 = tail call <2 x float> @air.convert.f.v2f32.u.v2i32(<2 x i32> %23)
  %25 = tail call <2 x float> @air.convert.f.v2f32.u.v2i32(<2 x i32> %4)
  %26 = fdiv <2 x float> %24, %25
  %27 = tail call <2 x float> @llvm.fmuladd.v2f32(<2 x float> %26, <2 x float> splat (float 2.000000e+00), <2 x float> splat (float -1.000000e+00))
  %28 = shufflevector <2 x float> %27, <2 x float> poison, <4 x i32> <i32 0, i32 1, i32 poison, i32 poison>
  %29 = shufflevector <4 x float> %28, <4 x float> <float poison, float poison, float 5.000000e-01, float 1.000000e+00>, <4 x i32> <i32 0, i32 1, i32 6, i32 7>
  %30 = insertvalue <{ <4 x float>, <4 x float>, <2 x float>, i32 }> undef, <4 x float> %29, 0
  %31 = insertvalue <{ <4 x float>, <4 x float>, <2 x float>, i32 }> %30, <4 x float> splat (float 0x3F70101020000000), 1
  %32 = insertvalue <{ <4 x float>, <4 x float>, <2 x float>, i32 }> %31, <2 x float> zeroinitializer, 2
  %33 = insertvalue <{ <4 x float>, <4 x float>, <2 x float>, i32 }> %32, i32 %16, 3
  ret <{ <4 x float>, <4 x float>, <2 x float>, i32 }> %33
}

declare <2 x float> @llvm.fmuladd.v2f32(<2 x float>, <2 x float>, <2 x float>)

define <4 x float> @ask_color(<4 x float> %0, <4 x float> returned %1, <2 x float> %2, i32 %3) {
  ret <4 x float> %1
}

define <4 x float> @ask_dot(<4 x float> %0, <4 x float> %1, <2 x float> noundef %2) {
  %4 = shufflevector <2 x float> %2, <2 x float> poison, <4 x i32> <i32 0, i32 1, i32 poison, i32 poison>
  %5 = insertelement <4 x float> %4, float 1.000000e+00, i64 3
  %6 = shufflevector <4 x float> %5, <4 x float> %1, <4 x i32> <i32 0, i32 1, i32 6, i32 3>
  ret <4 x float> %6
}

define <4 x float> @ask_place(<4 x float> returned %0, <4 x float> %1, <2 x float> %2, i32 %3) {
  ret <4 x float> %0
}

define <4 x float> @ask_place_shown(<4 x float> %0, <4 x float> %1, <2 x float> %2, i32 %3) {
  %5 = shufflevector <2 x float> %2, <2 x float> poison, <4 x i32> <i32 0, i32 poison, i32 poison, i32 poison>
  %6 = shufflevector <4 x float> %0, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %7 = tail call <2 x i32> @air.convert.u.v2i32.f.v2f32(<2 x float> %6)
  %8 = mul <2 x i32> %7, splat (i32 3)
  %9 = and <2 x i32> %8, splat (i32 255)
  %10 = tail call <2 x float> @air.convert.f.v2f32.u.v2i32(<2 x i32> %9)
  %11 = fdiv <2 x float> %10, splat (float 2.550000e+02)
  %12 = shufflevector <2 x float> %11, <2 x float> poison, <4 x i32> <i32 0, i32 1, i32 poison, i32 poison>
  %13 = insertelement <4 x float> %12, float 1.000000e+00, i64 3
  %14 = shufflevector <4 x float> %13, <4 x float> %5, <4 x i32> <i32 0, i32 1, i32 4, i32 3>
  ret <4 x float> %14
}

declare <2 x i32> @air.convert.u.v2i32.f.v2f32(<2 x float>)

define <4 x float> @ask_number(<4 x float> %0, <4 x float> %1, <2 x float> %2, i32 %3, i1 noundef %4) {
  %6 = tail call float @air.convert.f.f32.u.i32(i32 %3)
  %7 = zext i1 %4 to i32
  %8 = tail call float @air.convert.f.f32.s.i32(i32 %7)
  %9 = insertelement <4 x float> <float poison, float poison, float 0.000000e+00, float 1.000000e+00>, float %6, i64 0
  %10 = insertelement <4 x float> %9, float %8, i64 1
  ret <4 x float> %10
}

define <4 x float> @ask_slopes(<4 x float> %0, <4 x float> %1, <2 x float> %2, i32 %3) {
  %5 = extractelement <2 x float> %2, i64 0
  %6 = tail call float @air.dfdx.f32(float %5)
  %7 = insertelement <4 x float> undef, float %6, i64 0
  %8 = tail call float @air.dfdy.f32(float %5)
  %9 = insertelement <4 x float> %7, float %8, i64 1
  %10 = extractelement <2 x float> %2, i64 1
  %11 = tail call float @air.dfdx.f32(float %10)
  %12 = insertelement <4 x float> %9, float %11, i64 2
  %13 = tail call float @air.dfdy.f32(float %10)
  %14 = insertelement <4 x float> %12, float %13, i64 3
  %15 = fmul <4 x float> %14, splat (float 6.400000e+01)
  ret <4 x float> %15
}

define <4 x float> @ask_slopes_of_some(<4 x float> %0, <4 x float> %1, <2 x float> %2, i32 %3) {
  %5 = shufflevector <4 x float> %0, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %6 = tail call <2 x i32> @air.convert.u.v2i32.f.v2f32(<2 x float> %5)
  %7 = extractelement <2 x i32> %6, i64 0
  %8 = extractelement <2 x i32> %6, i64 1
  %9 = xor i32 %7, %8
  %10 = and i32 %9, 1
  %11 = icmp eq i32 %10, 0
  br i1 %11, label %13, label %12

12:                                               ; preds = %4
  tail call void @air.discard_fragment()
  br label %13

13:                                               ; preds = %12, %4
  %14 = extractelement <2 x float> %2, i64 0
  %15 = tail call float @air.dfdx.f32(float %14)
  %16 = insertelement <4 x float> undef, float %15, i64 0
  %17 = tail call float @air.dfdy.f32(float %14)
  %18 = insertelement <4 x float> %16, float %17, i64 1
  %19 = extractelement <2 x float> %2, i64 1
  %20 = tail call float @air.dfdx.f32(float %19)
  %21 = insertelement <4 x float> %18, float %20, i64 2
  %22 = tail call float @air.dfdy.f32(float %19)
  %23 = insertelement <4 x float> %21, float %22, i64 3
  %24 = fmul <4 x float> %23, splat (float 6.400000e+01)
  ret <4 x float> %24
}

define <4 x float> @ask_textured(<4 x float> %0, <4 x float> %1, <2 x float> %2, i32 %3, ptr addrspace(1) readonly %4, ptr addrspace(2) readonly %5) {
  %7 = tail call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) readonly %4, ptr addrspace(2) readonly %5, <2 x float> %2, i1 true, <2 x i32> zeroinitializer, i1 false, float 0.000000e+00, float 0.000000e+00, i32 0)
  %8 = extractvalue { <4 x float>, i8 } %7, 0
  %9 = fmul <4 x float> %8, %1
  ret <4 x float> %9
}

define <4 x float> @ask_holes(<4 x float> %0, <4 x float> returned %1, <2 x float> %2, i32 %3) {
  %5 = shufflevector <4 x float> %0, <4 x float> poison, <2 x i32> <i32 0, i32 1>
  %6 = tail call <2 x i32> @air.convert.u.v2i32.f.v2f32(<2 x float> %5)
  %7 = extractelement <2 x i32> %6, i64 0
  %8 = udiv i32 %7, 3
  %9 = extractelement <2 x i32> %6, i64 1
  %10 = lshr i32 %9, 1
  %11 = add nuw i32 %8, %10
  %12 = and i32 %11, 1
  %13 = icmp eq i32 %12, 0
  br i1 %13, label %15, label %14

14:                                               ; preds = %4
  tail call void @air.discard_fragment()
  br label %15

15:                                               ; preds = %14, %4
  ret <4 x float> %1
}

define <{ <4 x float>, float }> @ask_own_depth(<4 x float> %0, <4 x float> %1, <2 x float> %2, i32 %3) {
  %5 = extractelement <2 x float> %2, i64 0
  %6 = insertvalue <{ <4 x float>, float }> undef, <4 x float> %1, 0
  %7 = insertvalue <{ <4 x float>, float }> %6, float %5, 1
  ret <{ <4 x float>, float }> %7
}

define <4 x float> @ask_over(<4 x float> %0, <4 x float> %1, <2 x float> %2, i32 %3, <4 x float> noundef %4) {
  %6 = shufflevector <4 x float> %4, <4 x float> poison, <3 x i32> <i32 2, i32 1, i32 0>
  %7 = shufflevector <4 x float> %1, <4 x float> poison, <3 x i32> <i32 0, i32 1, i32 2>
  %8 = fmul <3 x float> %7, splat (float 5.000000e-01)
  %9 = tail call <3 x float> @llvm.fmuladd.v3f32(<3 x float> %6, <3 x float> splat (float 5.000000e-01), <3 x float> %8)
  %10 = shufflevector <3 x float> %9, <3 x float> poison, <4 x i32> <i32 0, i32 1, i32 2, i32 poison>
  %11 = insertelement <4 x float> %10, float 1.000000e+00, i64 3
  ret <4 x float> %11
}

declare <3 x float> @llvm.fmuladd.v3f32(<3 x float>, <3 x float>, <3 x float>)

define <4 x float> @ask_counted(<4 x float> %0, <4 x float> %1, <2 x float> %2, i32 %3, <4 x float> noundef %4) {
  %6 = extractelement <4 x float> %4, i64 0
  %7 = tail call float @llvm.fmuladd.f32(float %6, float 2.550000e+02, float -5.000000e+00)
  %8 = tail call float @air.fabs.f32(float %7)
  %9 = fcmp olt float %8, 5.000000e-01
  %10 = extractelement <4 x float> %1, i64 0
  %11 = fmul float %10, 2.550000e+02
  %12 = select i1 %9, float %11, float 0.000000e+00
  %13 = insertelement <4 x float> poison, float %12, i64 0
  %14 = shufflevector <4 x float> %13, <4 x float> poison, <4 x i32> zeroinitializer
  ret <4 x float> %14
}

define <{ <4 x float>, <4 x float>, <4 x float> }> @ask_several(<4 x float> %0, <4 x float> %1, <2 x float> %2, i32 %3) {
  %5 = shufflevector <2 x float> %2, <2 x float> poison, <4 x i32> <i32 0, i32 1, i32 poison, i32 poison>
  %6 = shufflevector <4 x float> %5, <4 x float> <float poison, float poison, float 0.000000e+00, float 1.000000e+00>, <4 x i32> <i32 0, i32 1, i32 6, i32 7>
  %7 = shufflevector <4 x float> %1, <4 x float> undef, <4 x i32> <i32 3, i32 3, i32 3, i32 3>
  %8 = insertvalue <{ <4 x float>, <4 x float>, <4 x float> }> undef, <4 x float> %1, 0
  %9 = insertvalue <{ <4 x float>, <4 x float>, <4 x float> }> %8, <4 x float> %6, 1
  %10 = insertvalue <{ <4 x float>, <4 x float>, <4 x float> }> %9, <4 x float> %7, 2
  ret <{ <4 x float>, <4 x float>, <4 x float> }> %10
}

define void @ask_long(ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %0, ptr addrspace(2) noundef readonly align 4 dereferenceable(4) "air-buffer-no-alias" %1, i32 noundef %2) {
  %4 = or i32 %2, 1
  %5 = load i32, ptr addrspace(2) %1, align 4
  %6 = icmp eq i32 %5, 0
  br i1 %6, label %7, label %11

7:                                                ; preds = %11, %3
  %8 = phi i32 [ %4, %3 ], [ %15, %11 ]
  %9 = zext i32 %2 to i64
  %10 = getelementptr inbounds i32, ptr addrspace(1) %0, i64 %9
  store i32 %8, ptr addrspace(1) %10, align 4
  ret void

11:                                               ; preds = %11, %3
  %12 = phi i32 [ %16, %11 ], [ 0, %3 ]
  %13 = phi i32 [ %15, %11 ], [ %4, %3 ]
  %14 = mul i32 %13, 1664525
  %15 = add i32 %14, 1013904223
  %16 = add nuw i32 %12, 1
  %17 = icmp eq i32 %16, %5
  br i1 %17, label %7, label %11
}

define void @ask_endless(ptr addrspace(1) noundef "air-buffer-no-alias" %0, i32 noundef %1) {
  %3 = getelementptr inbounds %"struct.metal::_atomic", ptr addrspace(1) %0, i64 1, i32 0
  %4 = tail call i32 @air.atomic.global.load.i32(ptr addrspace(1) %3, i32 0, i32 2, i1 true)
  %5 = icmp eq i32 %4, 0
  br i1 %5, label %6, label %12

6:                                                ; preds = %2
  %7 = getelementptr inbounds %"struct.metal::_atomic", ptr addrspace(1) %0, i64 0, i32 0
  br label %8

8:                                                ; preds = %8, %6
  %9 = tail call i32 @air.atomic.global.add.u.i32(ptr addrspace(1) %7, i32 1, i32 0, i32 2, i1 true)
  %10 = tail call i32 @air.atomic.global.load.i32(ptr addrspace(1) %3, i32 0, i32 2, i1 true)
  %11 = icmp eq i32 %10, 0
  br i1 %11, label %8, label %12

12:                                               ; preds = %8, %2
  ret void
}

define void @ask_nowhere(ptr addrspace(1) noundef writeonly "air-buffer-no-alias" %0, ptr addrspace(2) noundef readonly align 8 dereferenceable(8) "air-buffer-no-alias" %1, i32 noundef %2) {
  %4 = bitcast ptr addrspace(1) %0 to ptr addrspace(1)
  %5 = load i64, ptr addrspace(2) %1, align 8
  %6 = getelementptr inbounds i8, ptr addrspace(1) %4, i64 %5
  %7 = bitcast ptr addrspace(1) %6 to ptr addrspace(1)
  store i32 %2, ptr addrspace(1) %7, align 4
  ret void
}

declare float @air.fma.f32(float, float, float)

declare float @air.fmin.f32(float, float)

declare float @air.fmax.f32(float, float)

declare float @air.saturate.f32(float)

declare float @air.floor.f32(float)

declare float @air.ceil.f32(float)

declare float @air.rint.f32(float)

declare float @air.fabs.f32(float)

declare float @air.sqrt.f32(float)

declare float @air.rsqrt.f32(float)

declare float @air.exp2.f32(float)

declare float @air.log2.f32(float)

declare float @air.pow.f32(float, float)

declare float @air.sin.f32(float)

declare float @air.cos.f32(float)

declare float @air.atan2.f32(float, float)

declare float @air.tanh.f32(float)

declare float @air.exp.f32(float)

declare half @air.fma.f16(half, half, half)

declare half @air.fmin.f16(half, half)

declare half @air.fmax.f16(half, half)

declare half @air.saturate.f16(half)

declare half @air.floor.f16(half)

declare half @air.fabs.f16(half)

declare i32 @air.pack.unorm4x8.v4f32(<4 x float>)

declare i32 @air.pack.snorm2x16.v2f32(<2 x float>)

declare <4 x float> @air.unpack.unorm4x8.v4f32(i32)

declare i32 @air.pack.unorm2x16.v2f16(<2 x half>)

declare i32 @air.mul_hi.u.i32(i32, i32)

declare i32 @air.mul_hi.s.i32(i32, i32)

declare i32 @air.clz.i32(i32, i1)

declare i32 @air.popcount.i32(i32)

declare i32 @air.reverse_bits.i32(i32)

declare i32 @air.extract_bits.u.i32(i32, i32, i32)

declare i32 @air.insert_bits.u.i32(i32, i32, i32, i32)

declare i32 @air.add_sat.u.i32(i32, i32)

declare i32 @air.min.s.i32(i32, i32)

declare i32 @air.max.u.i32(i32, i32)

declare void @air.wg.barrier(i32, i32)

declare i64 @air.simd_ballot.i64(i1)

declare float @air.dfdx.f32(float)

declare float @air.dfdy.f32(float)

declare void @air.discard_fragment()

declare i32 @air.atomic.global.add.u.i32(ptr addrspace(1), i32, i32, i32, i1)

declare i32 @air.atomic.global.max.u.i32(ptr addrspace(1), i32, i32, i32, i1)

declare i32 @air.atomic.global.min.u.i32(ptr addrspace(1), i32, i32, i32, i1)

declare i32 @air.atomic.global.xor.u.i32(ptr addrspace(1), i32, i32, i32, i1)

declare i32 @air.atomic.global.or.u.i32(ptr addrspace(1), i32, i32, i32, i1)

declare float @air.atomic.global.add.f32(ptr addrspace(1), float, i32, i32, i1)

declare i32 @air.simd_sum.u.i32(i32)

declare i32 @air.simd_prefix_exclusive_sum.u.i32(i32)

declare i32 @air.simd_max.u.i32(i32)

declare i32 @air.simd_broadcast_first.u.i32(i32)

declare i32 @air.simd_shuffle.u.i32(i32, i16)

declare i32 @air.simd_or.u.i32(i32)

declare float @air.simd_min.f32(float)

declare { <4 x float>, i8 } @air.read_texture_2d.v4f32(ptr addrspace(1) readonly, <2 x i32>, i32, i32)

declare { <4 x float>, i8 } @air.read_texture_2d_array.v4f32(ptr addrspace(1) readonly, <2 x i32>, i32, i32, i32)

declare { <4 x float>, i8 } @air.sample_texture_2d_array.v4f32(ptr addrspace(1) readonly, ptr addrspace(2) readonly, <2 x float>, i32, i1, <2 x i32>, i1, float, float, i32)

declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) readonly, ptr addrspace(2) readonly, <2 x float>, i1, <2 x i32>, i1, float, float, i32)

declare { <4 x float>, i8 } @air.sample_texture_2d_grad.v4f32(ptr addrspace(1) readonly, ptr addrspace(2) readonly, <2 x float>, <2 x float>, <2 x float>, float, i1, <2 x i32>, i32)

declare { <4 x float>, i8 } @air.sample_texture_cube.v4f32(ptr addrspace(1) readonly, ptr addrspace(2) readonly, <3 x float>, i1, float, float, i32)

declare { <4 x float>, i8 } @air.read_texture_cube.v4f32(ptr addrspace(1) readonly, <2 x i32>, i32, i32, i32)

declare void @air.write_texture_cube.v4f32(ptr addrspace(1), <2 x i32>, i32, <4 x float>, i32, i32)

declare { <4 x float>, i8 } @air.sample_texture_3d.v4f32(ptr addrspace(1) readonly, ptr addrspace(2) readonly, <3 x float>, i1, <3 x i32>, i1, float, float, i32)

declare { float, i8 } @air.sample_compare_depth_2d.f32(ptr addrspace(1) readonly, ptr addrspace(2) readonly, i32, <2 x float>, float, i1, <2 x i32>, i1, float, float, i32)

declare { float, i8 } @air.sample_depth_2d.f32(ptr addrspace(1) readonly, ptr addrspace(2) readonly, i32, <2 x float>, i1, <2 x i32>, i1, float, float, i32)

declare { <4 x float>, i8 } @air.gather_texture_2d.v4f32(ptr addrspace(1) readonly, ptr addrspace(2) readonly, <2 x float>, i1, <2 x i32>, i32, i32)

declare void @air.write_texture_2d.v4f32(ptr addrspace(1), <2 x i32>, <4 x float>, i32, i32)

declare i32 @air.atomic.global.load.i32(ptr addrspace(1), i32, i32, i1)

!air.kernel = !{!0, !6, !16, !20, !21, !23, !26, !29, !36, !39, !40, !48, !55, !59, !60, !65, !68, !74, !75, !78, !81, !84, !87, !90, !91, !95, !98, !102, !105, !109}
!air.vertex = !{!112, !124, !129}
!air.fragment = !{!132, !140, !143, !147, !150, !154, !156, !157, !161, !163, !168, !171, !172}
!air.sampler_states = !{!177, !178}
!air.version = !{!179}
!air.language_version = !{!180}
!0 = !{ptr @ask_store, !1, !2}
!1 = !{}
!2 = !{!3, !4, !5}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"in"}
!4 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!5 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!6 = !{ptr @ask_where, !1, !7}
!7 = !{!8, !9, !10, !11, !12, !13, !14, !15}
!8 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!9 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint3", !"air.arg_name", !"at"}
!10 = !{i32 2, !"air.threads_per_grid", !"air.arg_type_name", !"uint3", !"air.arg_name", !"all"}
!11 = !{i32 3, !"air.threadgroup_position_in_grid", !"air.arg_type_name", !"uint3", !"air.arg_name", !"group"}
!12 = !{i32 4, !"air.thread_position_in_threadgroup", !"air.arg_type_name", !"uint3", !"air.arg_name", !"in_group"}
!13 = !{i32 5, !"air.thread_index_in_threadgroup", !"air.arg_type_name", !"uint", !"air.arg_name", !"index"}
!14 = !{i32 6, !"air.threads_per_threadgroup", !"air.arg_type_name", !"uint3", !"air.arg_name", !"size"}
!15 = !{i32 7, !"air.threadgroups_per_grid", !"air.arg_type_name", !"uint3", !"air.arg_name", !"groups"}
!16 = !{ptr @ask_exact, !1, !17}
!17 = !{!18, !19, !5}
!18 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"float2", !"air.arg_name", !"in"}
!19 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"out"}
!20 = !{ptr @ask_close, !1, !17}
!21 = !{ptr @ask_halves, !1, !22}
!22 = !{!18, !4, !5}
!23 = !{ptr @ask_converted, !1, !24}
!24 = !{!25, !4, !5}
!25 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"in"}
!26 = !{ptr @ask_whole, !1, !27}
!27 = !{!28, !4, !5}
!28 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"uint2", !"air.arg_name", !"in"}
!29 = !{ptr @ask_bytes, !1, !30}
!30 = !{!31, !32, !33, !34, !35}
!31 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 12, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"packed_float3", !"air.arg_name", !"in"}
!32 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 1, !"air.arg_type_align_size", i32 1, !"air.arg_type_name", !"uchar", !"air.arg_name", !"bytes"}
!33 = !{i32 2, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 2, !"air.arg_type_align_size", i32 2, !"air.arg_type_name", !"ushort", !"air.arg_name", !"shorts"}
!34 = !{i32 3, !"air.buffer", !"air.location_index", i32 3, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"float", !"air.arg_name", !"sums"}
!35 = !{i32 4, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!36 = !{ptr @ask_askew, !1, !37}
!37 = !{!38, !4, !5}
!38 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 1, !"air.arg_type_align_size", i32 1, !"air.arg_type_name", !"uchar", !"air.arg_name", !"in"}
!39 = !{ptr @ask_scratch, !1, !2}
!40 = !{ptr @ask_atomics, !1, !41}
!41 = !{!42, !44, !45, !47}
!42 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.struct_type_info", !43, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"metal::_atomic", !"air.arg_name", !"all"}
!43 = !{i32 0, i32 4, i32 0, !"uint", !"__s"}
!44 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"in"}
!45 = !{i32 2, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.struct_type_info", !46, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"metal::_atomic", !"air.arg_name", !"sum"}
!46 = !{i32 0, i32 4, i32 0, !"float", !"__s"}
!47 = !{i32 3, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!48 = !{ptr @ask_meets, !1, !49}
!49 = !{!8, !50, !51, !52, !53, !54}
!50 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 3, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"shared"}
!51 = !{i32 2, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"place"}
!52 = !{i32 3, !"air.threads_per_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"all"}
!53 = !{i32 4, !"air.thread_index_in_threadgroup", !"air.arg_type_name", !"uint", !"air.arg_name", !"at"}
!54 = !{i32 5, !"air.threads_per_threadgroup", !"air.arg_type_name", !"uint2", !"air.arg_name", !"size"}
!55 = !{ptr @ask_together, !1, !56}
!56 = !{!3, !4, !5, !57, !58}
!57 = !{i32 3, !"air.thread_index_in_simdgroup", !"air.arg_type_name", !"ushort", !"air.arg_name", !"lane"}
!58 = !{i32 4, !"air.threads_per_simdgroup", !"air.arg_type_name", !"ushort", !"air.arg_name", !"lanes"}
!59 = !{ptr @ask_apart, !1, !2}
!60 = !{ptr @ask_texels, !1, !61}
!61 = !{!62, !63, !64, !47}
!62 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.read", !"air.arg_type_name", !"texture2d<float, read>", !"air.arg_name", !"t"}
!63 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"uint4", !"air.arg_name", !"at"}
!64 = !{i32 2, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"out"}
!65 = !{ptr @ask_layers, !1, !66}
!66 = !{!67, !63, !64, !47}
!67 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d_array<float, sample>", !"air.arg_name", !"t"}
!68 = !{ptr @ask_samples, !1, !69}
!69 = !{!70, !71, !72, !73, !35}
!70 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!71 = !{i32 1, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!72 = !{i32 2, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"at"}
!73 = !{i32 3, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"out"}
!74 = !{ptr @ask_slanted, !1, !69}
!75 = !{ptr @ask_sides, !1, !76}
!76 = !{!77, !71, !72, !73, !35}
!77 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texturecube<float, sample>", !"air.arg_name", !"t"}
!78 = !{ptr @ask_side_texels, !1, !79}
!79 = !{!80, !63, !64, !47}
!80 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.read", !"air.arg_type_name", !"texturecube<float, read>", !"air.arg_name", !"t"}
!81 = !{ptr @ask_sides_written, !1, !82}
!82 = !{!83, !9}
!83 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.write", !"air.arg_type_name", !"texturecube<float, write>", !"air.arg_name", !"t"}
!84 = !{ptr @ask_deep, !1, !85}
!85 = !{!86, !71, !72, !73, !35}
!86 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture3d<float, sample>", !"air.arg_name", !"t"}
!87 = !{ptr @ask_shadows, !1, !88}
!88 = !{!89, !71, !72, !73, !35}
!89 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"depth2d<float, sample>", !"air.arg_name", !"t"}
!90 = !{ptr @ask_gathers, !1, !69}
!91 = !{ptr @ask_chosen, !1, !92}
!92 = !{!93, !71, !94, !73, !35}
!93 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 4, !"air.sample", !"air.arg_type_name", !"array<texture2d<float, sample>, 4>", !"air.arg_name", !"t"}
!94 = !{i32 2, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"which"}
!95 = !{ptr @ask_cubic, !1, !96}
!96 = !{!70, !97, !64, !47}
!97 = !{i32 1, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"at"}
!98 = !{ptr @ask_written, !1, !99}
!99 = !{!100, !101}
!100 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<float, write>", !"air.arg_name", !"t"}
!101 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"at"}
!102 = !{ptr @ask_long, !1, !103}
!103 = !{!8, !104, !5}
!104 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 4, !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"turns"}
!105 = !{ptr @ask_endless, !1, !106}
!106 = !{!107, !108}
!107 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.struct_type_info", !43, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"metal::_atomic", !"air.arg_name", !"out"}
!108 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"i", !"air.arg_unused"}
!109 = !{ptr @ask_nowhere, !1, !110}
!110 = !{!8, !111, !5}
!111 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 8, !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"ulong", !"air.arg_name", !"far"}
!112 = !{ptr @ask_corners, !113, !118}
!113 = !{!114, !115, !116, !117}
!114 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"at"}
!115 = !{!"air.vertex_output", !"generated(5colorDv4_f)", !"air.arg_type_name", !"float4", !"air.arg_name", !"color"}
!116 = !{!"air.vertex_output", !"generated(5placeDv2_f)", !"air.arg_type_name", !"float2", !"air.arg_name", !"place"}
!117 = !{!"air.vertex_output", !"generated(6numberj)", !"air.arg_type_name", !"uint", !"air.arg_name", !"number"}
!118 = !{!119, !121, !122, !123}
!119 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.struct_type_info", !120, !"air.arg_type_size", i32 48, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"ask_corner", !"air.arg_name", !"corners"}
!120 = !{i32 0, i32 16, i32 0, !"float4", !"at", i32 16, i32 16, i32 0, !"float4", !"color", i32 32, i32 16, i32 0, !"float4", !"more"}
!121 = !{i32 1, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"move"}
!122 = !{i32 2, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!123 = !{i32 3, !"air.instance_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"n"}
!124 = !{ptr @ask_dots, !125, !127}
!125 = !{!114, !115, !126}
!126 = !{!"air.point_size", !"air.arg_type_name", !"float", !"air.arg_name", !"size"}
!127 = !{!119, !128}
!128 = !{i32 1, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!129 = !{ptr @ask_mosaic, !113, !130}
!130 = !{!131, !128}
!131 = !{i32 0, !"air.buffer", !"air.buffer_size", i32 8, !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"uint2", !"air.arg_name", !"grid"}
!132 = !{ptr @ask_color, !133, !135}
!133 = !{!134}
!134 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!135 = !{!136, !137, !138, !139}
!136 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"at", !"air.arg_unused"}
!137 = !{i32 1, !"air.fragment_input", !"generated(5colorDv4_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"color"}
!138 = !{i32 2, !"air.fragment_input", !"generated(5placeDv2_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float2", !"air.arg_name", !"place", !"air.arg_unused"}
!139 = !{i32 3, !"air.fragment_input", !"generated(6numberj)", !"air.flat", !"air.arg_type_name", !"uint", !"air.arg_name", !"number", !"air.arg_unused"}
!140 = !{ptr @ask_dot, !133, !141}
!141 = !{!136, !137, !142}
!142 = !{i32 2, !"air.point_coord", !"air.arg_type_name", !"float2", !"air.arg_name", !"at"}
!143 = !{ptr @ask_place, !133, !144}
!144 = !{!145, !146, !138, !139}
!145 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"at"}
!146 = !{i32 1, !"air.fragment_input", !"generated(5colorDv4_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"color", !"air.arg_unused"}
!147 = !{ptr @ask_place_shown, !133, !148}
!148 = !{!145, !146, !149, !139}
!149 = !{i32 2, !"air.fragment_input", !"generated(5placeDv2_f)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float2", !"air.arg_name", !"place"}
!150 = !{ptr @ask_number, !133, !151}
!151 = !{!136, !146, !138, !152, !153}
!152 = !{i32 3, !"air.fragment_input", !"generated(6numberj)", !"air.flat", !"air.arg_type_name", !"uint", !"air.arg_name", !"number"}
!153 = !{i32 4, !"air.front_facing", !"air.arg_type_name", !"bool", !"air.arg_name", !"front"}
!154 = !{ptr @ask_slopes, !133, !155}
!155 = !{!136, !146, !149, !139}
!156 = !{ptr @ask_slopes_of_some, !133, !148}
!157 = !{ptr @ask_textured, !133, !158}
!158 = !{!136, !137, !149, !139, !159, !160}
!159 = !{i32 4, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"t"}
!160 = !{i32 5, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!161 = !{ptr @ask_holes, !133, !162}
!162 = !{!145, !137, !138, !139}
!163 = !{ptr @ask_own_depth, !164, !167}
!164 = !{!165, !166}
!165 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"color"}
!166 = !{!"air.depth", !"air.depth_qualifier", !"air.any", !"air.arg_type_name", !"float", !"air.arg_name", !"depth"}
!167 = !{!136, !137, !149, !139}
!168 = !{ptr @ask_over, !133, !169}
!169 = !{!136, !137, !138, !139, !170}
!170 = !{i32 4, !"air.render_target", i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"before"}
!171 = !{ptr @ask_counted, !133, !169}
!172 = !{ptr @ask_several, !173, !167}
!173 = !{!174, !175, !176}
!174 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"a"}
!175 = !{!"air.render_target", i32 1, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"b"}
!176 = !{!"air.render_target", i32 2, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"c"}
!177 = !{!"air.sampler_state", ptr addrspace(2) @__air_sampler_state}
!178 = !{!"air.sampler_state", ptr addrspace(2) @__air_sampler_state.1}
!179 = !{i32 2, i32 7, i32 0}
!180 = !{!"Metal", i32 3, i32 2, i32 0}
