// TurnedTextures.h: the pass that stores a turned picture. Included by NativeBridgeMetalFrontend.mm before NBCommandBuffer's
// methods, which name the turned textures a buffer has drawn into; the texture itself is made in newTextureWithDescriptor:iosurface:plane:
// (docs/ios27/METAL-ROTATION.md).
#pragma once
// Turned textures. CoreAnimation draws a display that shows the interface on its side into the display's own surfaces through
// a texture whose descriptor carries a rotation (a private property of Metal's descriptor; 3 on a phone held in landscape) and
// the turned size (1792 x 828 over a surface of 828 x 1792 with 3328 bytes a row): the GPU is to store the picture turned, so
// that the surface still holds what the panel scans out. No Vulkan image can lie over the surface that way, so the texture the
// caller gets is one of the asked shape in device memory (everything drawn into it and sampled from it is as the caller means
// it), and every command buffer that drew into it ends with one more pass: a triangle over the surface's own texture that
// reads the picture through the turn (TurnShaders.metal). The surface is written before the buffer completes, which is when
// the window server hands it to the display. Cost: one pass over the screen per frame while the interface is turned.
#include "TurnShaders.inc"          // sweet_turn_metallib[]: TurnShaders.metal, built by the bundle's script
static std::mutex gTurnLock;
static id<MTLLibrary> gTurnLibrary;
static id<MTLSamplerState> gTurnSampler;
static NSMutableDictionary<NSNumber *,id<MTLRenderPipelineState>> *gTurnPipelines;
static std::atomic<uint64_t> gTurnPasses;
// The pipeline that writes a surface of this pixel format through this turn (1, 2 or 3 quarter turns), or nil with the reason logged.
static id<MTLRenderPipelineState> sweetTurnPipeline(MTLPixelFormat format,NSUInteger turn) {
 if(turn<1 || turn>3 || !gDeviceObject)return nil;
 std::lock_guard<std::mutex> lock(gTurnLock);
 id<MTLDevice> device=(id<MTLDevice>)gDeviceObject;NSError *error=nil;
 if(!gTurnPipelines)gTurnPipelines=[NSMutableDictionary dictionary];
 NSNumber *key=@(((uint64_t)format<<2)|turn);
 if(id<MTLRenderPipelineState> made=gTurnPipelines[key])return made;
 if(!gTurnLibrary) {
  dispatch_data_t data=dispatch_data_create(sweet_turn_metallib,sizeof sweet_turn_metallib,nullptr,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
  gTurnLibrary=[device newLibraryWithData:data error:&error];
  if(!gTurnLibrary){NBLOG(@"native-metal: turned textures: the library was refused: %@",error.localizedDescription);return nil;}
 }
 if(!gTurnSampler) {
  MTLSamplerDescriptor *sd=[MTLSamplerDescriptor new];
  sd.minFilter=MTLSamplerMinMagFilterNearest;sd.magFilter=MTLSamplerMinMagFilterNearest;sd.mipFilter=MTLSamplerMipFilterNotMipmapped;
  sd.sAddressMode=MTLSamplerAddressModeClampToEdge;sd.tAddressMode=MTLSamplerAddressModeClampToEdge;
  gTurnSampler=[device newSamplerStateWithDescriptor:sd];
  if(!gTurnSampler)return nil;
 }
 MTLRenderPipelineDescriptor *pd=[MTLRenderPipelineDescriptor new];
 pd.vertexFunction=[gTurnLibrary newFunctionWithName:@"sweet_turn_vert"];
 pd.fragmentFunction=[gTurnLibrary newFunctionWithName:[NSString stringWithFormat:@"sweet_turn_frag_%lu",(unsigned long)turn]];
 pd.colorAttachments[0].pixelFormat=format;
 id<MTLRenderPipelineState> state=(pd.vertexFunction && pd.fragmentFunction)?[device newRenderPipelineStateWithDescriptor:pd error:&error]:nil;
 if(!state){NBLOG(@"native-metal: turned textures: no pipeline for format %lu turn %lu: %@",(unsigned long)format,(unsigned long)turn,error.localizedDescription);return nil;}
 gTurnPipelines[key]=state;
 return state;
}
// Before the commit: each turned texture this buffer may have written goes into its surface.
static void sweetEncodeTurns(NBCommandBuffer *commandBuffer) {
 NSSet *turned=[commandBuffer.turned copy];[commandBuffer.turned removeAllObjects];
 for(NBTexture *picture in turned) {
  NBTexture *target=picture.turnedTarget;
  id<MTLRenderPipelineState> state=sweetTurnPipeline(target.pixelFormat,picture.turn);
  if(!state){[commandBuffer refuse:@"turned texture: no pipeline"];return;}
  MTLRenderPassDescriptor *pass=[MTLRenderPassDescriptor renderPassDescriptor];
  pass.colorAttachments[0].texture=(id<MTLTexture>)target;
  pass.colorAttachments[0].loadAction=MTLLoadActionDontCare;pass.colorAttachments[0].storeAction=MTLStoreActionStore;
  id<MTLRenderCommandEncoder> encoder=[(id<MTLCommandBuffer>)commandBuffer renderCommandEncoderWithDescriptor:pass];
  [encoder setRenderPipelineState:state];
  [encoder setFragmentTexture:(id<MTLTexture>)picture atIndex:0];
  [encoder setFragmentSamplerState:gTurnSampler atIndex:0];
  [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
  [encoder endEncoding];
  gTurnPasses++;
 }
 [commandBuffer.turned removeAllObjects];      // (the pass above reads the picture: it is not a new write of it)
}
