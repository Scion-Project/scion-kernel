// ArgumentEncoder.h: MTLArgumentEncoder over ArgumentLayout.h, from a function's argument buffer or from a list of descriptors, and
// the names it writes (gpuResourceID). Needs nothing of the frontend (ArgumentBuffers.h is where the two meet), so
// tests/argument-encoder-test.sh runs it on a Mac beside the encoder of a real device and compares what the two write.
#pragma once
#import "StageReflection.h"
#include "ArgumentLayout.h"

@interface NBArgumentEncoder : NSObject <MTLArgumentEncoder> {
 @public
 airreflect::ArgumentLayout _layout;
}
@property(nonatomic,strong) id<MTLDevice> device;
@property(atomic,copy) NSString *label;
@property(nonatomic,strong) id<MTLBuffer> nb_buffer;
@property(nonatomic) NSUInteger nb_offset;
@end

static NBArgumentEncoder *NBMakeArgumentEncoder(id<MTLDevice> device,airreflect::ArgumentLayout layout) {
 NBArgumentEncoder *e=[NBArgumentEncoder new];
 e.device=device;e->_layout=std::move(layout);
 return e;
}

@implementation NBArgumentEncoder
- (NSUInteger)encodedLength {return (NSUInteger)_layout.size;}
- (NSUInteger)alignment {return (NSUInteger)_layout.align;}
- (void)setArgumentBuffer:(id<MTLBuffer>)buffer offset:(NSUInteger)offset {self.nb_buffer=buffer;self.nb_offset=offset;}
- (void)setArgumentBuffer:(id<MTLBuffer>)buffer startOffset:(NSUInteger)start arrayElement:(NSUInteger)element {
 [self setArgumentBuffer:buffer offset:start+element*self.encodedLength];
}
// Where `id` is written, for a member of that kind; NULL, and said, when the set has none or the buffer does not hold it.
- (void *)nb_at:(NSUInteger)index kind:(airreflect::ArgumentPlace::Kind)kind {
 static const char *const kinds[]={"buffer","texture","sampler","number"};
 uint64_t offset=0;
 const airreflect::ArgumentPlace *place=_layout.find(index,&offset);
 if(!place || place->kind!=kind){NBKLOG(@"argument encoder: index %lu is no %s of this argument buffer",(unsigned long)index,kinds[kind]);return nullptr;}
 char *bytes=(char *)self.nb_buffer.contents;
 if(!bytes || self.nb_offset+offset+place->stride>self.nb_buffer.length){
  NBKLOG(@"argument encoder: index %lu: %s",(unsigned long)index,bytes?"past the end of the buffer":"no buffer the CPU can write");return nullptr;
 }
 return bytes+self.nb_offset+offset;
}
- (void)nb_write:(uint64_t)name at:(NSUInteger)index kind:(airreflect::ArgumentPlace::Kind)kind {
 if(void *p=[self nb_at:index kind:kind])memcpy(p,&name,sizeof name);
}
static uint64_t NBNameOf(MTLResourceID name) {
 uint64_t v;
 static_assert(sizeof v==sizeof name,"MTLResourceID is eight bytes");
 memcpy(&v,&name,sizeof v);
 return v;
}
- (void)setBuffer:(id<MTLBuffer>)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index {
 [self nb_write:buffer?buffer.gpuAddress+offset:0 at:index kind:airreflect::ArgumentPlace::Buffer];
}
- (void)setTexture:(id<MTLTexture>)texture atIndex:(NSUInteger)index {
 [self nb_write:texture?NBNameOf(texture.gpuResourceID):0 at:index kind:airreflect::ArgumentPlace::Texture];
}
- (void)setSamplerState:(id<MTLSamplerState>)sampler atIndex:(NSUInteger)index {
 [self nb_write:sampler?NBNameOf(sampler.gpuResourceID):0 at:index kind:airreflect::ArgumentPlace::Sampler];
}
- (void)setBuffers:(const id<MTLBuffer> __unsafe_unretained *)buffers offsets:(const NSUInteger *)offsets withRange:(NSRange)range {
 for(NSUInteger i=0;i<range.length;i++)[self setBuffer:buffers[i] offset:offsets[i] atIndex:range.location+i];
}
- (void)setTextures:(const id<MTLTexture> __unsafe_unretained *)textures withRange:(NSRange)range {
 for(NSUInteger i=0;i<range.length;i++)[self setTexture:textures[i] atIndex:range.location+i];
}
- (void)setSamplerStates:(const id<MTLSamplerState> __unsafe_unretained *)samplers withRange:(NSRange)range {
 for(NSUInteger i=0;i<range.length;i++)[self setSamplerState:samplers[i] atIndex:range.location+i];
}
- (void *)constantDataAtIndex:(NSUInteger)index {return [self nb_at:index kind:airreflect::ArgumentPlace::Constant];}
// The argument buffer a pointer of this one leads to
- (id<MTLArgumentEncoder>)newArgumentEncoderForBufferAtIndex:(NSUInteger)index {
 uint64_t offset;
 const airreflect::ArgumentPlace *place=_layout.find(index,&offset);
 if(!place || !place->set){NBKLOG(@"argument encoder: index %lu leads to no argument buffer",(unsigned long)index);return nil;}
 return NBMakeArgumentEncoder(self.device,airreflect::layoutOfSet(*place->set));
}
// What no function here can take out of an argument buffer: there is no index of such a kind to set
#define NB_NO_SUCH(one,many,type) \
- (void)one:(id<type>)what atIndex:(NSUInteger)index {(void)what;NBKLOG(@"argument encoder: %s index %lu: not in this driver",#one,(unsigned long)index);} \
- (void)many:(const id<type> __unsafe_unretained *)what withRange:(NSRange)range {(void)what;NBKLOG(@"argument encoder: %s index %lu: not in this driver",#many,(unsigned long)range.location);}
NB_NO_SUCH(setRenderPipelineState,setRenderPipelineStates,MTLRenderPipelineState)
NB_NO_SUCH(setComputePipelineState,setComputePipelineStates,MTLComputePipelineState)
NB_NO_SUCH(setIndirectCommandBuffer,setIndirectCommandBuffers,MTLIndirectCommandBuffer)
NB_NO_SUCH(setVisibleFunctionTable,setVisibleFunctionTables,MTLVisibleFunctionTable)
NB_NO_SUCH(setIntersectionFunctionTable,setIntersectionFunctionTables,MTLIntersectionFunctionTable)
NB_NO_SUCH(setDepthStencilState,setDepthStencilStates,MTLDepthStencilState)
#undef NB_NO_SUCH
- (void)setAccelerationStructure:(id<MTLAccelerationStructure>)what atIndex:(NSUInteger)index {
 (void)what;NBKLOG(@"argument encoder: setAccelerationStructure index %lu: not in this driver",(unsigned long)index);
}
@end

// -[MTLDevice newArgumentEncoderWithArguments:]
static id<MTLArgumentEncoder> NBEncoderOfDescriptors(id<MTLDevice> device,NSArray<MTLArgumentDescriptor *> *arguments) {
 std::vector<airreflect::ArgumentWanted> wanted;
 for(MTLArgumentDescriptor *a in arguments)wanted.push_back({a.index,(unsigned)a.dataType,a.arrayLength,a.constantBlockAlignment});
 airreflect::ArgumentLayout layout;
 std::string error;
 if(!wanted.empty() && airreflect::layoutOfDescriptors(wanted,layout,error))return NBMakeArgumentEncoder(device,std::move(layout));
 NBKLOG(@"argument encoder: %s",wanted.empty()?"no arguments":error.c_str());
 return nil;
}
// -[MTLDevice newArgumentEncoderWithBufferBinding:]: a binding of this file's own reflection
static id<MTLArgumentEncoder> NBEncoderOfBinding(id<MTLDevice> device,id binding) {
 if([binding isKindOfClass:NBStageBinding.class] && ((NBStageBinding *)binding)->_argument.type.argumentBuffer)
  return NBMakeArgumentEncoder(device,airreflect::layoutOfSet(((NBStageBinding *)binding)->_argument.type));
 NBKLOG(@"argument encoder: %@ is no argument buffer",binding);
 return nil;
}
// -[MTLFunction newArgumentEncoderWithBufferIndex:reflection:]
static id<MTLArgumentEncoder> NBEncoderOfFunction(id<MTLDevice> device,id function,NSUInteger index,id __autoreleasing *reflection) {
 for(NBStageBinding *b in NBStageFactsOf(function).bindings) {
  if(b.type!=MTLBindingTypeBuffer || b.index!=index)continue;
  if(reflection)*reflection=b;
  return NBEncoderOfBinding(device,b);
 }
 NBKLOG(@"argument encoder: the function has no buffer %lu",(unsigned long)index);
 return nil;
}
