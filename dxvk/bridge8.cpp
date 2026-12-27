/* Typed x86 Direct3D 8 -> native ARM64 DXVK boundary: libdxvk_d3d8.so, which is a layer over libdxvk_d3d9.so. Built only
 * for a game whose build.json says "direct3d8": true. The host's side is d3d8_dxvk.inc. As in bridge.cpp, native pointers
 * never enter guest memory: objects are wrapped, and a lock hands out a copy that the unlock writes back. */
#include <d3d8.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>

extern "C" {
void *void_dxvk_guest_memory(uint32_t,uint32_t,int);
uint32_t void_dxvk_guest_alloc(uint32_t);
void void_dxvk_guest_free(uint32_t);
void void_dxvk_host_log(const char *);
void *void_dxvk8_unwrap_guest(uint32_t);
uint32_t void_dxvk8_wrap_native(unsigned,void *);
void *void_dxvk_native_window();
int void_android_render_ready();
void void_android_window_ack(uint32_t);
void *void_android_window_current(uint32_t *,int);
void void_native_worker_affinity_begin();
void void_native_worker_affinity_end();
}
/* bridge.cpp */
void *void_dxvk_native_library();
void void_dxvk_native_set_size(uint32_t,uint32_t);
void void_dxvk_native_get_size(uint32_t &,uint32_t &);
void void_dxvk_native_count(bool draw);
void void_dxvk_native_sample();

namespace {
#include "bridge8_metadata.inc"

template<class T>T *memory(uint32_t va,size_t count=1,bool write=false) {
  if(!va)return nullptr;
  if(count>UINT32_MAX/sizeof(T))throw std::runtime_error("guest span overflow");
  return static_cast<T*>(void_dxvk_guest_memory(va,uint32_t(count*sizeof(T)),write));
}
template<class T>T &ref(uint32_t va,bool write=false) {
  if(!va)throw std::runtime_error("NULL required guest pointer");
  return *memory<T>(va,1,write);
}
uint32_t narrow_size(uint64_t n){if(n>UINT32_MAX)throw std::runtime_error("guest size overflow");return uint32_t(n);}
template<class T>uint32_t wrap(T *p){
  if(!p)return 0;
  if constexpr(std::is_same_v<T,IDirect3DBaseTexture8>||std::is_same_v<T,IDirect3DResource8>){
    switch(p->GetType()){
      case D3DRTYPE_TEXTURE:return void_dxvk8_wrap_native(unsigned(Kind::IDirect3DTexture8),p);
      case D3DRTYPE_CUBETEXTURE:return void_dxvk8_wrap_native(unsigned(Kind::IDirect3DCubeTexture8),p);
      case D3DRTYPE_VOLUMETEXTURE:return void_dxvk8_wrap_native(unsigned(Kind::IDirect3DVolumeTexture8),p);
      case D3DRTYPE_VERTEXBUFFER:return void_dxvk8_wrap_native(unsigned(Kind::IDirect3DVertexBuffer8),p);
      case D3DRTYPE_INDEXBUFFER:return void_dxvk8_wrap_native(unsigned(Kind::IDirect3DIndexBuffer8),p);
      default:throw std::runtime_error("unknown D3D8 resource type");
    }
  }
  return void_dxvk8_wrap_native(unsigned(KindOf<T>::value),p);
}
template<class T>T *object(uint32_t va){return static_cast<T*>(void_dxvk8_unwrap_guest(va));}
struct Context{Kind kind;void *self;unsigned slot;const uint32_t *a;};
struct WorkerAffinityScope {
  WorkerAffinityScope(){void_native_worker_affinity_begin();}
  ~WorkerAffinityScope(){void_native_worker_affinity_end();}
};

/* ---- the Android surface of a device (as in bridge.cpp) */
std::map<void*,ANativeWindow*> device_windows;
std::map<void*,uint32_t> focus_windows;                 /* the guest's own handles, for GetCreationParameters */
struct WindowLease {
  ANativeWindow *value;
  WindowLease():value(static_cast<ANativeWindow*>(void_dxvk_native_window())){}
  ~WindowLease(){if(value)ANativeWindow_release(value);}
  ANativeWindow *take(){auto *p=value;value=nullptr;return p;}
};
ANativeWindow *device_window(void *device){auto it=device_windows.find(device);return it==device_windows.end()?nullptr:it->second;}
uint32_t surface_status(void *device) {
  uint32_t serial;void *current=void_android_window_current(&serial,0);
  if(!current||!void_android_render_ready()){void_android_window_ack(serial);return D3DERR_DEVICELOST;}
  if(current!=device_window(device)){void_android_window_ack(serial);return D3DERR_DEVICENOTRESET;}
  return D3D_OK;
}
RECT aspect_destination(ANativeWindow *window) {
  uint32_t lw,lh;void_dxvk_native_get_size(lw,lh);int width=ANativeWindow_getWidth(window),height=ANativeWindow_getHeight(window);
  double scale=std::min(double(width)/lw,double(height)/lh);
  int rw=int(std::lround(lw*scale)),rh=int(std::lround(lh*scale));
  return {LONG((width-rw)/2),LONG((height-rh)/2),LONG((width+rw)/2),LONG((height+rh)/2)};
}

/* ---- methods whose arguments say enough by their types */
size_t elements(const Context &c,const char *method,size_t index) {
  if((!strcmp(method,"SetClipPlane")||!strcmp(method,"GetClipPlane"))&&index==1)return 4;
  if((!strcmp(method,"SetPaletteEntries")||!strcmp(method,"GetPaletteEntries"))&&index==1)return 256;
  if(!strcmp(method,"Clear")&&index==1)return c.a[0];
  if(!strcmp(method,"CopyRects")&&(index==1||index==4))return c.a[2];
  if(!strcmp(method,"DrawRectPatch")&&index==1)return 4;
  if(!strcmp(method,"DrawTriPatch")&&index==1)return 3;
  return 1;
}
template<class T,class=void>struct IsInterface:std::false_type{};
template<class T>struct IsInterface<T,std::void_t<decltype(KindOf<std::remove_cv_t<T>>::value)>>:std::true_type{};
template<class T,class Enable=void>struct Argument {
  T value;
  Argument(const Context &c,size_t i,const char*) {
    if constexpr(std::is_same_v<T,float>)memcpy(&value,&c.a[i],4);
    else value=T(c.a[i]);
  }
  operator T(){return value;}
  void finish(bool){}
};
template<class T>struct Argument<T*,std::enable_if_t<!IsInterface<T>::value&&!std::is_pointer_v<T>>> {
  T *value;
  Argument(const Context &c,size_t i,const char *name):value(memory<T>(c.a[i],elements(c,name,i),!std::is_const_v<T>)){}
  operator T*(){return value;}
  void finish(bool){}
};
template<class T>struct Argument<T*,std::enable_if_t<IsInterface<T>::value>> {
  T *value;
  Argument(const Context &c,size_t i,const char*):value(object<T>(c.a[i])){}
  operator T*(){return value;}
  void finish(bool){}
};
template<class T>struct Argument<T**,std::enable_if_t<IsInterface<T>::value>> {
  T *value=nullptr;uint32_t *out;
  Argument(const Context &c,size_t i,const char*):out(memory<uint32_t>(c.a[i],1,true)){}
  operator T**(){return out?&value:nullptr;}
  void finish(bool ok){if(out){*out=ok?wrap(value):0;if(!ok&&value)value->Release();}}
};
template<class O,class R,class...A,size_t...I>
uint32_t invoke_impl(Context &c,R(O::*method)(A...),const char *name,std::index_sequence<I...>) {
  std::tuple<Argument<A>...> args{Argument<A>(c,I,name)...};
  auto *self=static_cast<O*>(c.self);
  if constexpr(std::is_void_v<R>){(self->*method)(static_cast<A>(std::get<I>(args))...);(std::get<I>(args).finish(true),...);return 0;}
  else {R result=(self->*method)(static_cast<A>(std::get<I>(args))...);bool ok=true;if constexpr(std::is_same_v<R,HRESULT>)ok=SUCCEEDED(result);(std::get<I>(args).finish(ok),...);return uint32_t(result);}
}
template<class O,class R,class...A>uint32_t invoke(Context &c,R(O::*method)(A...),const char *name){return invoke_impl(c,method,name,std::index_sequence_for<A...>{});}

/* ---- the device */
/* The guest's D3DPRESENT_PARAMETERS: 13 dwords, a window handle at 6. The picture always goes to the Android surface, and
 * the frame limiter paces it, so the game's wish for vertical sync is the only interval that is kept. */
D3DPRESENT_PARAMETERS native_parameters(uint32_t va,ANativeWindow *window) {
  auto *p=memory<uint32_t>(va,13,true);if(!p)throw std::runtime_error("NULL presentation parameters");
  if(!window)throw std::runtime_error("Android surface unavailable");
  D3DPRESENT_PARAMETERS v{};
  v.BackBufferWidth=p[0];v.BackBufferHeight=p[1];v.BackBufferFormat=D3DFORMAT(p[2]);v.BackBufferCount=p[3];
  v.MultiSampleType=D3DMULTISAMPLE_TYPE(p[4]);v.SwapEffect=D3DSWAPEFFECT(p[5]);v.hDeviceWindow=reinterpret_cast<HWND>(window);v.Windowed=TRUE;
  v.EnableAutoDepthStencil=p[8];v.AutoDepthStencilFormat=D3DFORMAT(p[9]);v.Flags=p[10];
  /* A windowed swap chain without vertical sync, unless the swap effect asks for it (DXVK's rule for Direct3D 8). */
  if(p[12]==D3DPRESENT_INTERVAL_ONE&&v.MultiSampleType==D3DMULTISAMPLE_NONE&&v.BackBufferCount<=1)v.SwapEffect=D3DSWAPEFFECT_COPY_VSYNC;
  return v;
}
void parameters_taken(uint32_t va,const D3DPRESENT_PARAMETERS &v,const char *what) {
  auto *p=memory<uint32_t>(va,13,true);
  uint32_t w=v.BackBufferWidth,h=v.BackBufferHeight;
  if(!w||!h)void_dxvk_native_get_size(w,h);
  p[0]=w;p[1]=h;if(!p[3])p[3]=1;
  void_dxvk_native_set_size(w,h);
  void_dxvk_host_log(("D3D8 device "+std::string(what)+" "+std::to_string(w)+"x"+std::to_string(h)+", format "+std::to_string(p[2])).c_str());
}
uint32_t create_device(Context &c) {
  WorkerAffinityScope workers;
  auto *out=memory<uint32_t>(c.a[5],1,true);if(!out)return D3DERR_INVALIDCALL;*out=0;
  WindowLease next;if(!next.value)return D3DERR_DEVICELOST;
  D3DPRESENT_PARAMETERS pp=native_parameters(c.a[4],next.value);IDirect3DDevice8 *device=nullptr;
  HRESULT hr=static_cast<IDirect3D8*>(c.self)->CreateDevice(c.a[0],D3DDEVTYPE(c.a[1]),reinterpret_cast<HWND>(next.value),c.a[3],&pp,&device);
  if(SUCCEEDED(hr)){parameters_taken(c.a[4],pp,"created");device_windows[device]=next.take();focus_windows[device]=c.a[2];*out=wrap(device);}
  return hr;
}
uint32_t reset(Context &c) {
  WorkerAffinityScope workers;
  WindowLease next;if(!next.value)return D3DERR_DEVICELOST;
  D3DPRESENT_PARAMETERS pp=native_parameters(c.a[0],next.value);
  HRESULT hr=static_cast<IDirect3DDevice8*>(c.self)->Reset(&pp);
  if(SUCCEEDED(hr)){
    parameters_taken(c.a[0],pp,"reset");
    auto *old=device_windows[c.self];device_windows[c.self]=next.take();if(old)ANativeWindow_release(old);
  }return hr;
}
uint32_t present(Context &c) {
  void_dxvk_native_sample();
  if(c.a[3])return D3DERR_INVALIDCALL;
  if(c.kind!=Kind::IDirect3DDevice8)return static_cast<IDirect3DSwapChain8*>(c.self)->Present(memory<const RECT>(c.a[0]),memory<const RECT>(c.a[1]),nullptr,nullptr);
  uint32_t serial;void *current=void_android_window_current(&serial,0);auto *window=device_window(c.self);
  if(!current||!void_android_render_ready()||current!=window){void_android_window_ack(serial);return D3DERR_DEVICELOST;}
  const RECT *src=memory<const RECT>(c.a[0]),*dst=memory<const RECT>(c.a[1]);RECT aspect{};
  if(!dst){aspect=aspect_destination(window);dst=&aspect;}
  HRESULT hr=static_cast<IDirect3DDevice8*>(c.self)->Present(src,dst,nullptr,nullptr);
  void_dxvk_native_sample();
  if(FAILED(hr)&&surface_status(c.self)!=D3D_OK)return D3DERR_DEVICELOST;   /* a surface replaced during the call */
  if(SUCCEEDED(hr))void_android_window_ack(serial);
  return hr;
}

/* ---- shaders: tokens up to the end marker. A comment is skipped by its length, and a `def` by its register and four floats,
 * which may look like any token. */
const DWORD *shader_code(uint32_t va) {
  if(!va)return nullptr;
  uint32_t version=ref<uint32_t>(va);if((version>>16)!=0xfffe&&(version>>16)!=0xffff)throw std::runtime_error("invalid shader header");
  for(uint32_t offset=4;offset<(1u<<20);offset+=4){
    uint32_t token=ref<uint32_t>(va+offset);
    if(token==0x0000ffff)return memory<const DWORD>(va,offset/4+1);
    if((token&0x8000ffff)==0xfffe)offset+=((token>>16)&0x7fff)*4;
    else if((token&0x8000ffff)==D3DSIO_DEF)offset+=5*4;
  }
  throw std::runtime_error("unterminated shader");
}
const DWORD *vertex_declaration(uint32_t va) {
  for(uint32_t i=0;i<4096;++i)if(ref<uint32_t>(va+i*4)==0xffffffffu)return memory<const DWORD>(va,i+1);
  throw std::runtime_error("unterminated vertex declaration");
}
uint32_t shader_text(Context &c,const char *name) {
  auto *d=static_cast<IDirect3DDevice8*>(c.self);auto *size=memory<DWORD>(c.a[2],1,true);if(!size)return D3DERR_INVALIDCALL;
  void *out=memory<uint8_t>(c.a[1],*size,true);
  if(!strcmp(name,"GetVertexShaderDeclaration"))return d->GetVertexShaderDeclaration(c.a[0],out,size);
  if(!strcmp(name,"GetVertexShaderFunction"))return d->GetVertexShaderFunction(c.a[0],out,size);
  return d->GetPixelShaderFunction(c.a[0],out,size);
}

/* ---- draws from the game's own memory */
size_t vertex_count(uint32_t type,uint32_t count){switch(type){case 1:return count;case 2:return size_t(count)*2;case 3:return size_t(count)+1;case 4:return size_t(count)*3;case 5:case 6:return size_t(count)+2;default:throw std::runtime_error("invalid primitive type");}}
uint32_t draw_up(Context &c,bool indexed) {
  auto *d=static_cast<IDirect3DDevice8*>(c.self);
  if(!indexed)return d->DrawPrimitiveUP(D3DPRIMITIVETYPE(c.a[0]),c.a[1],memory<const uint8_t>(c.a[2],vertex_count(c.a[0],c.a[1])*c.a[3]),c.a[3]);
  size_t isize=c.a[5]==D3DFMT_INDEX16?2:c.a[5]==D3DFMT_INDEX32?4:0;if(!isize)return D3DERR_INVALIDCALL;
  return d->DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE(c.a[0]),c.a[1],c.a[2],c.a[3],memory<const uint8_t>(c.a[4],vertex_count(c.a[0],c.a[3])*isize),D3DFORMAT(c.a[5]),memory<const uint8_t>(c.a[6],(size_t(c.a[1])+c.a[2])*c.a[7]),c.a[7]);
}

/* ---- locks */
struct Mapping{uint32_t guest;uint8_t *native;uint32_t row_pitch,slice_pitch,row_bytes,rows,slices;bool readonly;};
std::map<std::pair<void*,uint32_t>,Mapping> mappings;
bool blocks(D3DFORMAT f){return f==D3DFMT_DXT1||f==D3DFMT_DXT2||f==D3DFMT_DXT3||f==D3DFMT_DXT4||f==D3DFMT_DXT5;}
uint32_t rows_for(D3DFORMAT f,uint32_t h){return blocks(f)?(h+3)/4:h;}
uint32_t row_bytes(D3DFORMAT f,uint32_t w) {
  if(blocks(f))return ((w+3)/4)*(f==D3DFMT_DXT1?8:16);
  switch(f){
    case D3DFMT_A8:case D3DFMT_L8:case D3DFMT_P8:case D3DFMT_R3G3B2:case D3DFMT_A4L4:return w;
    case D3DFMT_R5G6B5:case D3DFMT_X1R5G5B5:case D3DFMT_A1R5G5B5:case D3DFMT_A4R4G4B4:case D3DFMT_X4R4G4B4:case D3DFMT_A8R3G3B2:
    case D3DFMT_A8L8:case D3DFMT_A8P8:case D3DFMT_V8U8:case D3DFMT_L6V5U5:case D3DFMT_D16:case D3DFMT_D16_LOCKABLE:case D3DFMT_D15S1:return narrow_size(uint64_t(w)*2);
    case D3DFMT_R8G8B8:return narrow_size(uint64_t(w)*3);
    case D3DFMT_A8R8G8B8:case D3DFMT_X8R8G8B8:case D3DFMT_A2B10G10R10:case D3DFMT_G16R16:case D3DFMT_V16U16:case D3DFMT_Q8W8V8U8:
    case D3DFMT_X8L8V8U8:case D3DFMT_W11V11U10:case D3DFMT_A2W10V10U10:case D3DFMT_D32:case D3DFMT_D24S8:case D3DFMT_D24X8:case D3DFMT_D24X4S4:return narrow_size(uint64_t(w)*4);
    case D3DFMT_UYVY:case D3DFMT_YUY2:return narrow_size(((uint64_t(w)+1)/2)*4);
    default:throw std::runtime_error("native locked format has no checked guest row layout");
  }
}
/* D3DLOCK_DISCARD counts for dynamic resources only: DXVK keeps what the others hold, so the copy needs it. */
uint32_t effective_flags(uint32_t flags,DWORD usage){return usage&D3DUSAGE_DYNAMIC?flags:flags&~uint32_t(D3DLOCK_DISCARD);}
/* A copy of the locked memory for the guest. What was there is not read back when the game says it discards it. */
uint32_t map_memory(void *self,uint32_t part,void *native,uint32_t pitch,uint32_t slice,uint32_t bytes,uint32_t rows,uint32_t slices,uint32_t flags) {
  if(!native||!bytes||!rows||!slices||pitch<bytes||slice<uint64_t(pitch)*(rows-1)+bytes)throw std::runtime_error("invalid native lock geometry");
  uint32_t length=narrow_size(uint64_t(slice)*(slices-1)+uint64_t(pitch)*(rows-1)+bytes),guest=void_dxvk_guest_alloc(length);if(!guest)throw std::bad_alloc();
  try {
    Mapping m{guest,static_cast<uint8_t*>(native),pitch,slice,bytes,rows,slices,(flags&D3DLOCK_READONLY)!=0};
    auto *destination=memory<uint8_t>(guest,length,true);
    if(!(flags&D3DLOCK_DISCARD))for(uint32_t z=0;z<slices;++z)for(uint32_t y=0;y<rows;++y)memcpy(destination+size_t(z)*slice+size_t(y)*pitch,m.native+size_t(z)*slice+size_t(y)*pitch,bytes);
    if(!mappings.emplace(std::make_pair(self,part),m).second)throw std::runtime_error("duplicate native lock");
  }catch(...){void_dxvk_guest_free(guest);throw;}
  return guest;
}
/* The guest's copy goes back before the native unlock, which `unlock` does. */
template<class F>uint32_t unmap_memory(void *self,uint32_t part,F unlock) {
  auto it=mappings.find({self,part});if(it==mappings.end())return D3DERR_INVALIDCALL;
  const Mapping m=it->second;
  if(!m.readonly){
    auto *source=memory<const uint8_t>(m.guest,size_t(m.slice_pitch)*(m.slices-1)+size_t(m.row_pitch)*(m.rows-1)+m.row_bytes);
    for(uint32_t z=0;z<m.slices;++z)for(uint32_t y=0;y<m.rows;++y)memcpy(m.native+size_t(z)*m.slice_pitch+size_t(y)*m.row_pitch,source+size_t(z)*m.slice_pitch+size_t(y)*m.row_pitch,m.row_bytes);
  }
  HRESULT hr=unlock();
  if(SUCCEEDED(hr)){void_dxvk_guest_free(m.guest);mappings.erase(it);}
  return hr;
}
/* D3DLOCK_READONLY is dropped: Windows hands out a managed buffer's own memory, and games write under a read-only lock. */
template<class T,class D>uint32_t buffer_lock(Context &c,bool unlock) {
  auto *buffer=static_cast<T*>(c.self);
  if(unlock)return unmap_memory(buffer,0,[&]{return buffer->Unlock();});
  if(mappings.count({buffer,0}))return D3DERR_INVALIDCALL;
  auto *out=memory<uint32_t>(c.a[2],1,true);if(!out)return D3DERR_INVALIDCALL;*out=0;
  D desc{};HRESULT hr=buffer->GetDesc(&desc);if(FAILED(hr))return hr;
  uint32_t offset=c.a[0],flags=c.a[3]&~uint32_t(D3DLOCK_READONLY);if(offset>desc.Size)return D3DERR_INVALIDCALL;
  uint32_t length=c.a[1]?c.a[1]:desc.Size-offset;if(!length||length>desc.Size-offset)return D3DERR_INVALIDCALL;
  BYTE *p=nullptr;hr=buffer->Lock(offset,c.a[1],&p,flags);
  if(SUCCEEDED(hr)){try{*out=map_memory(buffer,0,p,length,length,length,1,1,effective_flags(flags,desc.Usage));}catch(...){buffer->Unlock();throw;}}
  return hr;
}
uint32_t rect_lock(Context &c,bool unlock) {
  auto *t=c.kind==Kind::IDirect3DTexture8?static_cast<IDirect3DTexture8*>(c.self):nullptr;
  auto *q=c.kind==Kind::IDirect3DCubeTexture8?static_cast<IDirect3DCubeTexture8*>(c.self):nullptr;
  auto *s=static_cast<IDirect3DSurface8*>(c.self);
  auto face=D3DCUBEMAP_FACES(q?c.a[0]:0);uint32_t level=t?c.a[0]:q?c.a[1]:0,part=(uint32_t(face)<<16)|level;
  auto release=[&]{return t?t->UnlockRect(level):q?q->UnlockRect(face,level):s->UnlockRect();};
  if(unlock)return unmap_memory(c.self,part,release);
  if(mappings.count({c.self,part}))return D3DERR_INVALIDCALL;
  uint32_t shift=t?1:q?2:0;auto *out=memory<uint32_t>(c.a[shift],2,true);if(!out)return D3DERR_INVALIDCALL;
  auto *rect=memory<const RECT>(c.a[shift+1]);uint32_t flags=c.a[shift+2];D3DSURFACE_DESC desc{};
  HRESULT hr=t?t->GetLevelDesc(level,&desc):q?q->GetLevelDesc(level,&desc):s->GetDesc(&desc);if(FAILED(hr))return hr;
  uint32_t w=desc.Width,h=desc.Height;
  if(rect){if(rect->left<0||rect->top<0||rect->right<=rect->left||rect->bottom<=rect->top||uint32_t(rect->right)>w||uint32_t(rect->bottom)>h)return D3DERR_INVALIDCALL;w=rect->right-rect->left;h=rect->bottom-rect->top;}
  D3DLOCKED_RECT lock{};hr=t?t->LockRect(level,&lock,rect,flags):q?q->LockRect(face,level,&lock,rect,flags):s->LockRect(&lock,rect,flags);
  if(SUCCEEDED(hr)){
    try{uint32_t rows=rows_for(desc.Format,h);out[1]=map_memory(c.self,part,lock.pBits,uint32_t(lock.Pitch),narrow_size(uint64_t(lock.Pitch)*rows),row_bytes(desc.Format,w),rows,1,effective_flags(flags,desc.Usage));out[0]=uint32_t(lock.Pitch);}
    catch(...){release();throw;}
  }return hr;
}
uint32_t box_lock(Context &c,bool unlock) {
  auto *t=c.kind==Kind::IDirect3DVolumeTexture8?static_cast<IDirect3DVolumeTexture8*>(c.self):nullptr;auto *v=static_cast<IDirect3DVolume8*>(c.self);
  uint32_t level=t?c.a[0]:0,shift=t?1:0;auto release=[&]{return t?t->UnlockBox(level):v->UnlockBox();};
  if(unlock)return unmap_memory(c.self,level,release);
  if(mappings.count({c.self,level}))return D3DERR_INVALIDCALL;
  auto *out=memory<uint32_t>(c.a[shift],3,true);if(!out)return D3DERR_INVALIDCALL;auto *box=memory<const D3DBOX>(c.a[shift+1]);uint32_t flags=c.a[shift+2];
  D3DVOLUME_DESC desc{};HRESULT hr=t?t->GetLevelDesc(level,&desc):v->GetDesc(&desc);if(FAILED(hr))return hr;
  uint32_t w=desc.Width,h=desc.Height,z=desc.Depth;
  if(box){if(box->Right<=box->Left||box->Bottom<=box->Top||box->Back<=box->Front||box->Right>w||box->Bottom>h||box->Back>z)return D3DERR_INVALIDCALL;w=box->Right-box->Left;h=box->Bottom-box->Top;z=box->Back-box->Front;}
  D3DLOCKED_BOX lock{};hr=t?t->LockBox(level,&lock,box,flags):v->LockBox(&lock,box,flags);
  if(SUCCEEDED(hr)){
    try{out[2]=map_memory(c.self,level,lock.pBits,uint32_t(lock.RowPitch),uint32_t(lock.SlicePitch),row_bytes(desc.Format,w),rows_for(desc.Format,h),z,effective_flags(flags,desc.Usage));out[0]=uint32_t(lock.RowPitch);out[1]=uint32_t(lock.SlicePitch);}
    catch(...){release();throw;}
  }return hr;
}

/* ---- the rest that needs more than its types */
uint32_t query_interface(Context &c,bool container) {
  auto &iid=ref<GUID>(c.a[0]);auto *out=memory<uint32_t>(c.a[1],1,true);if(!out)return E_POINTER;*out=0;
  Kind kind=kind_for_iid(iid);if(kind==Kind::Count)return E_NOINTERFACE;void *native=nullptr;
  HRESULT hr=!container?static_cast<IUnknown*>(c.self)->QueryInterface(iid,&native):c.kind==Kind::IDirect3DSurface8?static_cast<IDirect3DSurface8*>(c.self)->GetContainer(iid,&native):static_cast<IDirect3DVolume8*>(c.self)->GetContainer(iid,&native);
  if(SUCCEEDED(hr)){
    if(kind==Kind::IDirect3DBaseTexture8)*out=wrap(static_cast<IDirect3DBaseTexture8*>(native));
    else if(kind==Kind::IDirect3DResource8)*out=wrap(static_cast<IDirect3DResource8*>(native));
    else *out=void_dxvk8_wrap_native(unsigned(kind),native);
  }return hr;
}
template<class T>uint32_t private_data(Context &c,T *p,const char *name) {
  auto &guid=ref<GUID>(c.a[0]);
  if(!strcmp(name,"FreePrivateData"))return p->FreePrivateData(guid);
  if(!strcmp(name,"SetPrivateData")){if(c.a[3]&D3DSPD_IUNKNOWN)return D3DERR_INVALIDCALL;return p->SetPrivateData(guid,memory<const uint8_t>(c.a[1],c.a[2]),c.a[2],c.a[3]);}
  auto *length=memory<DWORD>(c.a[2],1,true);if(!length)return D3DERR_INVALIDCALL;return p->GetPrivateData(guid,memory<uint8_t>(c.a[1],*length,true),length);
}
uint32_t special(Context &c,const char *name) {
  auto is=[name](const char *s){return !strcmp(name,s);};
  auto *d=static_cast<IDirect3DDevice8*>(c.self);
  if(is("QueryInterface"))return query_interface(c,false);
  if(is("GetContainer"))return query_interface(c,true);
  if(is("CreateDevice"))return create_device(c);
  if(is("Reset"))return reset(c);
  if(is("Present"))return present(c);
  if(is("TestCooperativeLevel")){uint32_t status=surface_status(c.self);return status?status:d->TestCooperativeLevel();}
  if(is("CreateAdditionalSwapChain"))return D3DERR_NOTAVAILABLE;            /* one surface, one swap chain */
  if(is("RegisterSoftwareDevice"))return D3DERR_INVALIDCALL;
  if(is("GetAdapterMonitor"))return static_cast<IDirect3D8*>(c.self)->GetAdapterMonitor(c.a[0])?0x70001:0;
  if(is("GetAdapterIdentifier")){
    /* 1068 bytes on Windows, which packs this structure to 4; the native one has 4 more at its end. */
    D3DADAPTER_IDENTIFIER8 id{};static_assert(offsetof(D3DADAPTER_IDENTIFIER8,WHQLLevel)==1064,"the guest's layout");
    auto *out=memory<uint8_t>(c.a[2],1068,true);if(!out)return D3DERR_INVALIDCALL;
    HRESULT hr=static_cast<IDirect3D8*>(c.self)->GetAdapterIdentifier(c.a[0],c.a[1],&id);if(SUCCEEDED(hr))memcpy(out,&id,1068);return hr;
  }
  if(is("GetCreationParameters")){
    D3DDEVICE_CREATION_PARAMETERS p{};HRESULT hr=d->GetCreationParameters(&p);if(FAILED(hr))return hr;
    auto *out=memory<uint32_t>(c.a[0],4,true);if(!out)return D3DERR_INVALIDCALL;out[0]=p.AdapterOrdinal;out[1]=p.DeviceType;out[2]=focus_windows[c.self];out[3]=p.BehaviorFlags;return hr;
  }
  if(is("CreateVertexShader")){auto *out=memory<DWORD>(c.a[2],1,true);if(!c.a[0]||!out)return D3DERR_INVALIDCALL;return d->CreateVertexShader(vertex_declaration(c.a[0]),shader_code(c.a[1]),out,c.a[3]);}
  if(is("CreatePixelShader")){auto *out=memory<DWORD>(c.a[1],1,true);if(!c.a[0]||!out)return D3DERR_INVALIDCALL;return d->CreatePixelShader(shader_code(c.a[0]),out);}
  if(is("SetVertexShaderConstant"))return d->SetVertexShaderConstant(c.a[0],memory<const float>(c.a[1],size_t(c.a[2])*4),c.a[2]);
  if(is("GetVertexShaderConstant"))return d->GetVertexShaderConstant(c.a[0],memory<float>(c.a[1],size_t(c.a[2])*4,true),c.a[2]);
  if(is("SetPixelShaderConstant"))return d->SetPixelShaderConstant(c.a[0],memory<const float>(c.a[1],size_t(c.a[2])*4),c.a[2]);
  if(is("GetPixelShaderConstant"))return d->GetPixelShaderConstant(c.a[0],memory<float>(c.a[1],size_t(c.a[2])*4,true),c.a[2]);
  if(is("GetVertexShaderDeclaration")||is("GetVertexShaderFunction")||is("GetPixelShaderFunction"))return shader_text(c,name);
  if(is("GetInfo"))return d->GetInfo(c.a[0],memory<uint8_t>(c.a[1],c.a[2],true),c.a[2]);
  if(is("DrawPrimitiveUP"))return draw_up(c,false);
  if(is("DrawIndexedPrimitiveUP"))return draw_up(c,true);
  if(is("Lock")||is("Unlock")){
    bool unlock=name[0]=='U';
    return c.kind==Kind::IDirect3DVertexBuffer8?buffer_lock<IDirect3DVertexBuffer8,D3DVERTEXBUFFER_DESC>(c,unlock):buffer_lock<IDirect3DIndexBuffer8,D3DINDEXBUFFER_DESC>(c,unlock);
  }
  if(is("LockRect")||is("UnlockRect"))return rect_lock(c,name[0]=='U');
  if(is("LockBox")||is("UnlockBox"))return box_lock(c,name[0]=='U');
  void_dxvk_host_log((std::string("Direct3D 8 method without a bridge: ")+name).c_str());return E_NOTIMPL;
}
/* The most frequent calls, without the look at a name. */
bool hot_device_call(IDirect3DDevice8 *d,unsigned slot,const uint32_t *a,uint32_t &result) {
  switch(slot) {
    case 37:result=uint32_t(d->SetTransform(D3DTRANSFORMSTATETYPE(a[0]),memory<const D3DMATRIX>(a[1])));return true;
    case 50:result=uint32_t(d->SetRenderState(D3DRENDERSTATETYPE(a[0]),a[1]));return true;
    case 61:result=uint32_t(d->SetTexture(a[0],object<IDirect3DBaseTexture8>(a[1])));return true;
    case 63:result=uint32_t(d->SetTextureStageState(a[0],D3DTEXTURESTAGESTATETYPE(a[1]),a[2]));return true;
    case 70:result=uint32_t(d->DrawPrimitive(D3DPRIMITIVETYPE(a[0]),a[1],a[2]));return true;
    case 71:result=uint32_t(d->DrawIndexedPrimitive(D3DPRIMITIVETYPE(a[0]),a[1],a[2],a[3],a[4]));return true;
    case 76:result=uint32_t(d->SetVertexShader(a[0]));return true;
    case 79:result=uint32_t(d->SetVertexShaderConstant(a[0],memory<const float>(a[1],size_t(a[2])*4),a[2]));return true;
    case 83:result=uint32_t(d->SetStreamSource(a[0],object<IDirect3DVertexBuffer8>(a[1]),a[2]));return true;
    case 85:result=uint32_t(d->SetIndices(object<IDirect3DIndexBuffer8>(a[0]),a[1]));return true;
    case 88:result=uint32_t(d->SetPixelShader(a[0]));return true;
    case 91:result=uint32_t(d->SetPixelShaderConstant(a[0],memory<const float>(a[1],size_t(a[2])*4),a[2]));return true;
    default:return false;
  }
}
}

extern "C" uint32_t void_dxvk8_native_release(void *p) {
  void_dxvk_native_count(false);
  uint32_t refs=static_cast<IUnknown*>(p)->Release();
  if(!refs){auto it=device_windows.find(p);if(it!=device_windows.end()){ANativeWindow_release(it->second);device_windows.erase(it);}focus_windows.erase(p);}
  return refs;
}
extern "C" uint32_t void_dxvk8_native_create(uint32_t sdk) {
  try {
    WorkerAffinityScope workers;
    if(!void_dxvk_native_library())return 0;
    void *library=dlopen("libdxvk_d3d8.so",RTLD_NOW|RTLD_LOCAL);if(!library){void_dxvk_host_log(dlerror());return 0;}
    using Create=IDirect3D8*(*)(UINT);auto create=reinterpret_cast<Create>(dlsym(library,"Direct3DCreate8"));if(!create){void_dxvk_host_log(dlerror());return 0;}
    return wrap(create(sdk));
  }catch(const std::exception &e){void_dxvk_host_log(e.what());return 0;}
}
extern "C" uint32_t void_dxvk8_native_call(unsigned kind,void *native,unsigned slot,const uint32_t *args) {
  bool device=Kind(kind)==Kind::IDirect3DDevice8;
  void_dxvk_native_count(device&&slot>=70&&slot<=73);
  try {
    if(device){uint32_t result;if(hot_device_call(static_cast<IDirect3DDevice8*>(native),slot,args,result))return result;}
    Context c{Kind(kind),native,slot,args};const char *name=nullptr;
    switch(c.kind) {
#include "bridge8_special_names.inc"
      default:break;
    }
    if(name)return special(c,name);
    switch(c.kind) {
#include "bridge8_dispatch.inc"
      default:break;
    }
    void_dxvk_host_log("Unsupported Direct3D 8 slot");return E_NOTIMPL;
  }catch(const std::bad_alloc &e){void_dxvk_host_log(e.what());return E_OUTOFMEMORY;}
  catch(const std::exception &e){void_dxvk_host_log((std::string(e.what())+" (Direct3D 8 kind "+std::to_string(kind)+" slot "+std::to_string(slot)+")").c_str());return D3DERR_INVALIDCALL;}
}
