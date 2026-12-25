// StageReflection.h: the reflection objects of render and compute pipelines and the vertex attributes of functions, as a device
// of the vendor hands them out, over AirStages.h. Included by NativeBridgeMetalFrontend.mm after KernelLibraries.h, whose record
// of where a function came from (NBKInfoOf) and type objects (NBKMakeType) it uses; a function without that record has no
// reflection, as before. Nothing is read before somebody asks. Tested against a real device: tests/stage-reflection-test.sh.
//
// After danstronics' RenderReflection.h (https://github.com/danstronics/ios27-s9plus-exynos, 25 December 2026): Weather's sky
// and the VFX framework bind their resources by the names a pipeline's reflection gives and drew nothing without one.
#pragma once
#import "KernelLibraries.h"
#include "AirStages.h"

// One entry of a stage's argument tables. The older MTLArgument's selectors have the same names and are answered by the same object.
@interface NBStageBinding : NSObject <MTLBufferBinding,MTLThreadgroupBinding,MTLTextureBinding> {
 @public
 airreflect::StageArgument _argument;
 BOOL _implied;     // a vertex buffer that only the vertex descriptor names
}
@end
@implementation NBStageBinding
- (NSString *)name {return @(_argument.name.c_str());}
- (MTLBindingType)type {return (MTLBindingType)_argument.kind;}
- (MTLBindingAccess)access {return (MTLBindingAccess)_argument.access;}
- (NSUInteger)index {return (NSUInteger)_argument.index;}
- (BOOL)isUsed {return _argument.used;}
- (BOOL)isActive {return _argument.used;}
- (BOOL)isArgument {return !_implied;}
- (NSUInteger)arrayLength {return (NSUInteger)_argument.count;}
- (NSUInteger)bufferAlignment {return (NSUInteger)_argument.type.align;}
- (NSUInteger)bufferDataSize {return (NSUInteger)_argument.type.size;}
- (MTLDataType)bufferDataType {return _argument.kind==airreflect::BindBuffer?(MTLDataType)_argument.type.dataType:MTLDataTypeNone;}
- (MTLStructType *)bufferStructType {
 return _argument.kind==airreflect::BindBuffer && !_implied && _argument.type.kind==airreflect::Type::Struct?(MTLStructType *)NBKMakeType(_argument.type):nil;
}
- (MTLPointerType *)bufferPointerType {
 if(_argument.kind!=airreflect::BindBuffer)return nil;
 airreflect::Type pointer;
 pointer.kind=airreflect::Type::Pointer;pointer.dataType=airreflect::DTPointer;
 pointer.element=std::make_shared<airreflect::Type>(_argument.type);
 return (MTLPointerType *)NBKMakeType(pointer);
}
- (NSUInteger)threadgroupMemoryAlignment {return (NSUInteger)_argument.type.align;}
- (NSUInteger)threadgroupMemoryDataSize {return (NSUInteger)_argument.type.size;}
- (NBKTextureType *)nb_texture {return _argument.kind==airreflect::BindTexture?(NBKTextureType *)NBKMakeType(_argument.type):nil;}
- (MTLTextureType)textureType {NBKTextureType *t=[self nb_texture];return t?t.textureType:MTLTextureType2D;}
- (MTLDataType)textureDataType {NBKTextureType *t=[self nb_texture];return t?t.textureDataType:MTLDataTypeNone;}
- (BOOL)isDepthTexture {return [self nb_texture].isDepthTexture;}
- (NSString *)description {
 airreflect::Stage one;one.arguments.push_back(_argument);
 return [NSString stringWithFormat:@"<NBStageBinding%s>",airreflect::describe(one).c_str()];
}
@end

@interface NBStageAttribute : MTLVertexAttribute {
 @public
 airreflect::StageInput _input;
}
@end
@implementation NBStageAttribute
- (NSString *)name {return @(_input.name.c_str());}
- (NSUInteger)attributeIndex {return (NSUInteger)_input.index;}
- (MTLDataType)attributeType {return (MTLDataType)_input.dataType;}
- (BOOL)isActive {return YES;}
- (BOOL)isPatchData {return NO;}
- (BOOL)isPatchControlPointData {return NO;}
@end

@interface NBRenderReflection : MTLRenderPipelineReflection
@property(nonatomic,copy) NSArray *nb_vertex;
@property(nonatomic,copy) NSArray *nb_fragment;
@end
@implementation NBRenderReflection
- (NSArray *)vertexBindings {return self.nb_vertex;}
- (NSArray *)fragmentBindings {return self.nb_fragment;}
- (NSArray *)tileBindings {return @[];}
- (NSArray *)objectBindings {return @[];}
- (NSArray *)meshBindings {return @[];}
- (NSArray *)vertexArguments {return self.nb_vertex;}
- (NSArray *)fragmentArguments {return self.nb_fragment;}
- (NSArray *)tileArguments {return @[];}
@end
@interface NBComputeReflection : MTLComputePipelineReflection
@property(nonatomic,copy) NSArray *nb_bindings;
@end
@implementation NBComputeReflection
- (NSArray *)bindings {return self.nb_bindings;}
- (NSArray *)arguments {return self.nb_bindings;}
@end

// A function's stage, read once.
@interface NBStageFacts : NSObject
@property(nonatomic,copy) NSArray *bindings;     // nil: could not be read (said once in the log)
@property(nonatomic,copy) NSArray *attributes;
@end
@implementation NBStageFacts
@end
static NBStageFacts *NBStageFactsOf(id function) {
 static char key;
 NBKFunctionInfo *info=NBKInfoOf(function);
 if(!info)return nil;
 @synchronized(info) {
  NBStageFacts *facts=objc_getAssociatedObject(info,&key);
  if(facts)return facts;
  facts=[NBStageFacts new];
  airreflect::Stage stage;
  std::string error;
  NSData *data=info.source.data;
  if(data.length && info.name.length && airreflect::reflectStage(data.bytes,data.length,info.name.UTF8String,stage,error)) {
   NSMutableArray *bindings=[NSMutableArray array],*attributes=[NSMutableArray array];
   for(const auto &a:stage.arguments){NBStageBinding *b=[NBStageBinding new];b->_argument=a;[bindings addObject:b];}
   for(const auto &i:stage.inputs){NBStageAttribute *a=[NBStageAttribute new];a->_input=i;[attributes addObject:a];}
   facts.bindings=bindings;facts.attributes=attributes;
  } else {
   NBKLOG(@"reflection: %@: %s",info.name,error.empty()?"its library's bytes are not known":error.c_str());
  }
  objc_setAssociatedObject(info,&key,facts,OBJC_ASSOCIATION_RETAIN);
  return facts;
 }
}
static NSArray *NBStageAttributes(id function) {return NBStageFactsOf(function).attributes?:@[];}

// The buffers a vertex function reads its attributes from are named by the pipeline's descriptor: "vertexBuffer.0" and so on in
// the order of their indices, as large as one step, and no arguments of the function.
static NSArray *NBVertexBuffers(NBStageFacts *facts,MTLVertexDescriptor *descriptor) {
 NSMutableArray *buffers=[NSMutableArray array];
 NSMutableIndexSet *seen=[NSMutableIndexSet indexSet];
 for(MTLVertexAttribute *a in facts.attributes) {
  if(a.attributeIndex>=31)continue;
  MTLVertexAttributeDescriptor *d=descriptor.attributes[a.attributeIndex];
  if(d.format!=MTLVertexFormatInvalid && d.bufferIndex<31)[seen addIndex:d.bufferIndex];
 }
 [seen enumerateIndexesUsingBlock:^(NSUInteger index,BOOL *){
  NBStageBinding *b=[NBStageBinding new];
  b->_implied=YES;
  b->_argument.name="vertexBuffer."+std::to_string(buffers.count);b->_argument.index=index;
  b->_argument.type.kind=airreflect::Type::Struct;b->_argument.type.dataType=airreflect::DTStruct;
  b->_argument.type.size=descriptor.layouts[index].stride;b->_argument.type.align=4;
  [buffers addObject:b];
 }];
 return buffers;
}
// MTLPipelineOption: BindingInfo (once ArgumentInfo) or BufferTypeInfo. Without either a device gives nil.
static bool NBWantsReflection(MTLPipelineOption options) {return (options&(MTLPipelineOptionBindingInfo|MTLPipelineOptionBufferTypeInfo))!=0;}
static MTLRenderPipelineReflection *NBReflectRender(MTLRenderPipelineDescriptor *d,MTLPipelineOption options) {
 if(!NBWantsReflection(options))return nil;
 NBStageFacts *vertex=NBStageFactsOf(d.vertexFunction),*fragment=d.fragmentFunction?NBStageFactsOf(d.fragmentFunction):nil;
 if(!vertex.bindings || (d.fragmentFunction && !fragment.bindings))return nil;
 NBRenderReflection *r=[NBRenderReflection new];
 r.nb_vertex=[NBVertexBuffers(vertex,d.vertexDescriptor) arrayByAddingObjectsFromArray:vertex.bindings];
 r.nb_fragment=fragment.bindings?:@[];
 return r;
}
static MTLComputePipelineReflection *NBReflectCompute(id function,MTLPipelineOption options) {
 NBStageFacts *facts=NBWantsReflection(options)?NBStageFactsOf(function):nil;
 if(!facts.bindings)return nil;
 NBComputeReflection *r=[NBComputeReflection new];
 r.nb_bindings=facts.bindings;
 return r;
}
