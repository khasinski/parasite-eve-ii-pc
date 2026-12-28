#include "port/backgrounds.h"
#include "main/areas.h"
#include "main/stream.h"
#include "background_capture_target.h"
#include "port/background_pack.h"
#include "port/gpu_state.h"
#include "port/foreground_stage.h"
#include "port/background_foreground.h"
#include <psyz/gpu.h>
#include <psyz/video.h>
#include <SDL3/SDL.h>
#include <libgpu.h>
#include <libetc.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { u_long addr,len,words[3]; } AtlasSelection;
typedef struct { DR_TPAGE mode; AtlasSelection selection; SPRT_16 sprite; } BackgroundTile;
static BackgroundTile tilePackets[480];
static DR_TPAGE restorePacket;
static DR_AREA opaqueClipPacket,opaqueRestorePacket;

static int selectAtlas(const u_long* words,int available,void* unused)
{
    (void)unused;
    if(available<3)return -1;
    uint64_t key=(uint64_t)(uint32_t)words[1]|((uint64_t)(uint32_t)words[2]<<32);
    Psyz_GpuSelectSpriteAtlas(key,(uint32_t)words[0]&0xffffff);
    return 3;
}

static uint16_t nativeRows[PE_BACKGROUND_PIXELS];
static uint64_t previousKey,observedKey;
static PeBackgroundPack currentPack;
static int packAvailable, nativeFallback;
static PeForegroundPack foregroundPack;
static int foregroundAvailable,packLocation[4];
static int materialPresented;
static int loadMovieMaterial(int x,int y,int w,int h);
static int movieAtlasReady;
static int movieRect[4];
static uint64_t movieAtlasKey;
static unsigned wideBackgroundTiles;
static int nativeFrameRequired;
static char packRoot[4096];
static int configured;
static int packConfigurationSet,packEnabled=1,packDirty;

int peBackgroundConfigurePack(const char* path,int enabled)
{
    if(!path || strlen(path)>=sizeof packRoot || strpbrk(path,"\r\n") || (enabled!=0 && enabled!=1))return 0;
    /* Re-selecting the same folder explicitly reloads edited/replaced artwork. */
    strcpy(packRoot,path);packEnabled=enabled;packDirty=1;
    /* Stop claiming the previous pack's side coverage immediately. Keep
     * the user's widescreen preference for rooms with valid wider art. */
    peBackgroundSetCoverage(0,0,320);peBackgroundSetCoverage(272,0,320);
    packConfigurationSet=1;
    return 1;
}

static struct { int y; PeBackgroundFrameInfo info; } frameInfo[2]={{.y=-1},{.y=-1}};
enum { GPU_AUDIT_MAX_SPRITES=8192 };
typedef struct {uint32_t words[4];PeGpuState state;} GpuSpriteAudit;
static GpuSpriteAudit* gpuAuditSprites;
static uint32_t* gpuAuditCommands;
static unsigned gpuAuditCommandWords;
enum {GPU_AUDIT_MAX_COMMAND_WORDS=262144};
static PeGpuState gpuAuditState;
static PeForegroundStage gpuAuditStage;
static int gpuAuditEnabled=-1,gpuAuditStarted,gpuAuditComplete,gpuAuditY;
static unsigned gpuAuditCount;
static unsigned foregroundDrawn,drawFrameIndex;
static void observeGpuSprite(const void* packet,unsigned offset,const uint32_t* words,unsigned count,const PeGpuState* state,void* context)
{
    if(count+1>GPU_AUDIT_MAX_COMMAND_WORDS-gpuAuditCommandWords) {gpuAuditComplete=0;return;}
    gpuAuditCommands[gpuAuditCommandWords++]=count;
    memcpy(gpuAuditCommands+gpuAuditCommandWords,words,count*4);gpuAuditCommandWords+=count;
    peForegroundStageObserve(packet,offset,words,count,state,&gpuAuditStage);
    (void)context;
    if(((words[0]>>24)&~3u)!=0x64)return;
    if(gpuAuditCount==GPU_AUDIT_MAX_SPRITES) {gpuAuditComplete=0;return;}
    GpuSpriteAudit* sprite=&gpuAuditSprites[gpuAuditCount++];
    memcpy(sprite->words,words,sizeof sprite->words);sprite->state=*state;
}
/* PE2's buffers are [0,239] and [272,511]. PsyZ's draw classifier
 * expects two contiguous display heights. Extend only the draw-time range;
 * drain all commands before restoring the real 240-line presentation range.
 * Raw GP1 avoids changing libgpu's cached DISPENV or the game's timing. */
static unsigned beginWideRender(int enabled,DISPENV* saved)
{
    if(!enabled || !Psyz_VideoGetWidescreen())return 240;
    GetDispEnv(saved);
    if(saved->isrgb24 || saved->disp.w!=320 || saved->disp.h!=240 ||
       (saved->screen.h && saved->screen.h!=240) || saved->screen.y<0 || saved->screen.y>2)return 240;
    DrawSync(0);Psyz_GpuDisplayCommand(0x07000000u|(256u<<10));
    return 256;
}
static void endWideRender(unsigned height,const DISPENV* saved)
{
    if(height!=256)return;
    DrawSync(0);
    unsigned start=saved->screen.y+(GetVideoMode()==MODE_PAL?0x13u:0x10u);
    Psyz_GpuDisplayCommand(0x07000000u|start|((start+240u)<<10));
}
void peBackgroundSubmitOt(const void* head,int allow_staging)
{
    PeBackgroundFrameInfo info;int foregroundReady=materialPresented && foregroundAvailable && packAvailable && packEnabled &&
        Psyz_VideoGetInternalResolution()>1 && peBackgroundGetFrameInfo(gpuAuditY,&info) && info.key==foregroundPack.background_key;
    for(unsigned i=0;i<4 && foregroundReady;i++)if((unsigned)info.location[i]!=foregroundPack.location[i])foregroundReady=0;
    PeGpuState before;int canReplace=0;
    if((gpuAuditEnabled==1 || foregroundReady) && gpuAuditComplete) {
        if(!gpuAuditStarted) {
            DRAWENV environment;GetDrawEnv(&environment);
            gpuAuditComplete=peGpuStateFromEnv(&gpuAuditState,&environment);gpuAuditStarted=1;
        }
        before=gpuAuditState;
        if(gpuAuditComplete && !peGpuWalkOt(&gpuAuditState,head,gpuAuditEnabled==1?observeGpuSprite:NULL,NULL))gpuAuditComplete=0;
        canReplace=gpuAuditComplete && foregroundReady;
    }
    int left,right;
    DISPENV savedDisplay;unsigned renderHeight=beginWideRender(peBackgroundGetCoverage(gpuAuditY,&left,&right),&savedDisplay);
    if(canReplace)foregroundDrawn+=peForegroundSubmitOt(head,&before,&foregroundPack,renderHeight,allow_staging);
    else DrawOTag((OT_TYPE*)head);
    endWideRender(renderHeight,&savedDisplay);
}
static int writeGpuAudit(const char* root,int buffer_y,const PeBackgroundFrameInfo* info)
{
    char path[4352];snprintf(path,sizeof path,"%s/gpu-state.json",root);
    FILE* file=fopen(path,"w");if(!file)return 0;
    fprintf(file,"{\"format\":\"pe2-gpu-state-audit-v1\",\"complete\":%s,\"buffer_y\":%d,\"key\":\"%016" PRIx64 "\",\"location\":[%d,%d,%d,%d,%d,%d],\"sprites\":[",
            gpuAuditStarted && gpuAuditComplete && gpuAuditY==buffer_y?"true":"false",buffer_y,info->key,
            info->location[0],info->location[1],info->location[2],info->location[3],info->location[4],info->location[5]);
    for(unsigned i=0;i<gpuAuditCount;i++) {
        const GpuSpriteAudit* sprite=&gpuAuditSprites[i];const PeGpuState* s=&sprite->state;
        const uint32_t* w=sprite->words;
        fprintf(file,"%s{\"command\":%u,\"position\":[%d,%d],\"size\":[%u,%u],\"uv\":[%u,%u],\"clut\":%u,\"clip\":[%d,%d,%d,%d],\"offset\":[%d,%d],\"draw_mode\":%u,\"texture_window\":%u,\"mask_mode\":%u}",
                i?",":"",w[0],(int)(int16_t)w[1],(int)(int16_t)(w[1]>>16),w[3]&65535,w[3]>>16,
                w[2]&255,(w[2]>>8)&255,w[2]>>16,s->clip_left,s->clip_top,
                s->clip_right-s->clip_left+1,s->clip_bottom-s->clip_top+1,s->offset_x,s->offset_y,
                s->draw_mode,s->texture_window,s->mask_mode);
    }
    fprintf(file,"],\"foreground_replacements\":%u,\"staging_free_pages\":\"%08" PRIx32 "\"}\n",foregroundDrawn,~gpuAuditStage.occupied);int failed=ferror(file);if(fclose(file))failed=1;
    if(failed) {remove(path);return 0;}
    snprintf(path,sizeof path,"%s/gpu-commands.bin",root);file=fopen(path,"wb");if(!file)return 0;
    for(unsigned i=0;i<gpuAuditCommandWords;i++)for(unsigned b=0;b<4;b++)fputc((gpuAuditCommands[i]>>(8*b))&255,file);
    failed=ferror(file);if(fclose(file))failed=1;
    if(failed)remove(path);return !failed;
}
static int frameSlot(int y)
{
    for(int i=0;i<2;i++)if(frameInfo[i].y==y)return i;
    int slot=frameInfo[0].y<0?0:1;
    frameInfo[slot].y=y;memset(&frameInfo[slot].info,0,sizeof frameInfo[slot].info);
    return slot;
}
typedef struct {
    POLY_FT4 quad;
    AtlasSelection selection;
} ReflectionTile;

enum { REFLECTION_TILE_CAPACITY = 8192 };
static ReflectionTile reflectionTiles[2][REFLECTION_TILE_CAPACITY];
static unsigned reflectionUsed[2];

int peBackgroundQueueReflection(void* slot,int buffer,const void* primitive)
{
    const POLY_FT4* q=primitive;
    if (!packAvailable || !materialPresented || Psyz_VideoGetInternalResolution()<=1 ||
        (unsigned)buffer>1 || q->x0 < -160 || q->y0 < -120 || q->x1 > 160 || q->y2 > 120 ||
        q->x1<=q->x0 || q->y2<=q->y0 || currentPack.left>0 || currentPack.right<320)
        return 0;
    int left=q->x0+160, right=q->x1+160, top=q->y0+120, bottom=q->y2+120;
    unsigned needed=((right-1)/16-left/16+1)*((bottom-1)/16-top/16+1);
    if (needed>REFLECTION_TILE_CAPACITY-reflectionUsed[buffer]) return 0;
    for (int y=top;y<bottom;) {
        int endY=SDL_min(bottom,(y/16+1)*16);
        for (int x=left;x<right;) {
            int endX=SDL_min(right,(x/16+1)*16);
            ReflectionTile* tile=&reflectionTiles[buffer][reflectionUsed[buffer]++];
            POLY_FT4* part=&tile->quad;
            *part=*q;
            setXY4(part,x-160,y-120,endX-160,y-120,x-160,endY-120,endX-160,endY-120);
            int u=q->u0+x-left, v=q->v0+y-top;
            setUV4(part,u,v,u+endX-x,v,u,v+endY-y,u+endX-x,v+endY-y);
            unsigned cell=(y/16)*((currentPack.right-currentPack.left)/16)+(x-currentPack.left)/16;
            setlen(&tile->selection,3);
            tile->selection.words[0]=0xf8200000u|cell;
            tile->selection.words[1]=(uint32_t)currentPack.key;
            tile->selection.words[2]=(uint32_t)(currentPack.key>>32);
            addPrim(slot,part);
            addPrim(slot,&tile->selection);
            x=endX;
        }
        y=endY;
    }
    return 1;
}

static int neoArkSurfaceWaterPlate(uint64_t key)
{
    return key==UINT64_C(0x7f09934f6f240f92) || key==UINT64_C(0xb8b60798c06d8be6) ||
           key==UINT64_C(0x152c38c815e721cd) || key==UINT64_C(0x064d6265a622547f) ||
           key==UINT64_C(0x48a3a1ab8f99d12b) ||
           key==UINT64_C(0x7b8a7db3b9adb980) || key==UINT64_C(0x627f5a434f854acc) ||
           key==UINT64_C(0xb4abcf5a0da9d3e3) || key==UINT64_C(0xa43450f64d772510);
}

/* Sample the same HD water plate across the native frame and its wings.
 * Each row keeps the wave phase and depth of the original draw command. */
int peBackgroundQueueSurfaceWater(void* slot,int buffer,int row,int sourceRow,int left,int right)
{
    if (!neoArkSurfaceWaterPlate(currentPack.key) ||
        !wideBackgroundTiles || !materialPresented || !packEnabled || !Psyz_GpuGetSpriteAtlasesEnabled() ||
        !peBackgroundGetWidescreen() || Psyz_VideoGetInternalResolution()<=1 || (unsigned)buffer>1 ||
        (unsigned)row>=240 || (unsigned)sourceRow>=240 || left>=right) return 0;
    int start=left==-160 ? currentPack.left : left+160;
    int end=right==160 ? currentPack.right : right+160;
    if (start<currentPack.left || end>currentPack.right) return 0;
    unsigned columns=(currentPack.right-currentPack.left)/16;
    if (columns>REFLECTION_TILE_CAPACITY-reflectionUsed[buffer]) return 0;
    int sample=row+SDL_clamp((sourceRow-row-12)/10,-1,1);
    sample=SDL_clamp(sample,0,239);
    for (int x=start;x<end;) {
        int column=(x-currentPack.left)/16, origin=currentPack.left+column*16;
        int next=SDL_min(end,origin+16);
        ReflectionTile* tile=&reflectionTiles[buffer][reflectionUsed[buffer]++];
        POLY_FT4* q=&tile->quad;
        setPolyFT4(q);setShadeTex(q,1);
        setXY4(q,x-160,row-120,next-160,row-120,x-160,row-119,next-160,row-119);
        setUV4(q,x-origin,sample,next-origin,sample,x-origin,sample+1,next-origin,sample+1);
        q->tpage=getTPage(2,0,512,0);
        setlen(&tile->selection,3);
        tile->selection.words[0]=0xf8a00000u|((sample/16)*columns+column);
        tile->selection.words[1]=(uint32_t)currentPack.key;
        tile->selection.words[2]=(uint32_t)(currentPack.key>>32);
        addPrim(slot,q);addPrim(slot,&tile->selection);
        x=next;
    }
    return 1;
}

/* Continue the tunnel glass refraction into the authored side panels. */
void peBackgroundQueueTunnelWater(void* slot,int buffer,int row,int sourceRow)
{
    const int stairsRight=currentPack.key==UINT64_C(0x34f5ad2fdb759e88);
    const int stairsLeft=currentPack.key==UINT64_C(0xd672f32774d90b36);
    const int frontalView=currentPack.key==UINT64_C(0x5df4c98391d50c18);
    const int sideView=currentPack.key==UINT64_C(0x9d86451905097616);
    if (!wideBackgroundTiles || !materialPresented || !packEnabled || !Psyz_GpuGetSpriteAtlasesEnabled() ||
        !peBackgroundGetWidescreen() || Psyz_VideoGetInternalResolution()<=1 ||
        (!frontalView && !sideView && !stairsRight && !stairsLeft) || (unsigned)buffer>1 ||
        (unsigned)sourceRow>=240 || (unsigned)row>=240) return;
    int columns=(currentPack.right-currentPack.left)/16;
    unsigned needed=columns-20;
    if (needed>REFLECTION_TILE_CAPACITY-reflectionUsed[buffer]) return;
    for (int x=currentPack.left;x<currentPack.right;x+=16) {
        if (x>=0 && x<320) continue;
        /* The metal strut is in front of the refracting glass. Its endpoints
         * are measured in native screen coordinates in the camera 8 artwork. */
        int beamStart=x<0 ? 58+x*65/100 : 78-(x-320)*145/100;
        int beamEnd=x<0 ? beamStart+11 : beamStart-24;
        int shift=(sourceRow-row-8)/3;
        int sample=row+shift;
        if (sample<0 || sample>=240 ||
            (frontalView && row>=SDL_min(beamStart,beamEnd)-6 && row<=SDL_max(beamStart,beamEnd)+6)) continue;
        int left=x, right=x+16;
        if (stairsRight || stairsLeft) {
            /* Clip glass on both the sampled and displayed row. The two
             * staircase cameras see the near rail on opposite sides. */
            int nearRail=stairsRight ? x>=320 : x<0;
            int deepest=SDL_max(row,sample);
            int extent=nearRail ? (38-deepest)*100/(stairsRight ? 94 : 91)
                                : (stairsRight ? (94-deepest)*100/38 : (80-deepest)*100/53);
            int postWidth=nearRail ? 7 : 5;
            left=SDL_max(left,x<0 ? -extent : 320+postWidth);
            right=SDL_min(right,x<0 ? -postWidth : 320+extent);
            if (left>=right) continue;
        }
        ReflectionTile* tile=&reflectionTiles[buffer][reflectionUsed[buffer]++];
        POLY_FT4* q=&tile->quad;
        setPolyFT4(q);
        setShadeTex(q,1);
        setXY4(q,left-160,row-120,right-160,row-120,left-160,row-119,right-160,row-119);
        int u0=left-x, u1=right-x;
        setUV4(q,u0,sample,u1,sample,u0,sample+1,u1,sample+1);
        q->tpage=getTPage(2,0,512,0);
        unsigned cell=(sample/16)*columns+(x-currentPack.left)/16;
        setlen(&tile->selection,3);
        tile->selection.words[0]=0xf8a00000u|cell;
        tile->selection.words[1]=(uint32_t)currentPack.key;
        tile->selection.words[2]=(uint32_t)(currentPack.key>>32);
        addPrim(slot,q);
        addPrim(slot,&tile->selection);
    }
}

void peBackgroundBeginFrame(int y)
{
    nativeFrameRequired=peBackgroundConsumeNativeFrame(y);
    if(nativeFrameRequired)peBackgroundSetCoverage(y,0,320);
    reflectionUsed[y!=0]=0;
    drawFrameIndex++;
    int slot=frameSlot(y);memset(&frameInfo[slot].info,0,sizeof frameInfo[slot].info);
    if(gpuAuditEnabled<0) {
        const char* enabled=getenv("PE2_DUMP_GPU_STATE");gpuAuditEnabled=enabled && !strcmp(enabled,"1");
        if(gpuAuditEnabled) {
            gpuAuditSprites=malloc(GPU_AUDIT_MAX_SPRITES*sizeof(*gpuAuditSprites));
            gpuAuditCommands=malloc(GPU_AUDIT_MAX_COMMAND_WORDS*4);
        }
    }
    peForegroundStageBegin(&gpuAuditStage,NULL);
    gpuAuditStarted=0;gpuAuditComplete=!gpuAuditEnabled || (gpuAuditSprites!=NULL && gpuAuditCommands!=NULL);gpuAuditCommandWords=0;gpuAuditCount=0;gpuAuditY=y;foregroundDrawn=0;materialPresented=0;
}
int peBackgroundGetFrameInfo(int y,PeBackgroundFrameInfo* info)
{
    if(!info)return 0;
    for(int i=0;i<2;i++)if(frameInfo[i].y==y && frameInfo[i].info.key) {*info=frameInfo[i].info;return 1;}
    return 0;
}

static int location[6],locationDirty=1;
void peBackgroundSetLocation(int stage,int area,int view,int room_state,int warp,int variant)
{
    int next[6]={stage,area,view,room_state,warp,variant};
    if(memcmp(location,next,sizeof location)) {memcpy(location,next,sizeof location);locationDirty=1;}
}

static void recordLocation(uint64_t key)
{
    const char* root=getenv("PE2_DUMP_BACKGROUNDS");
    if(!root || !*root)return;
    char path[4352];
    if(!SDL_CreateDirectory(root))return;
    int n=snprintf(path,sizeof path,"%s/observations.jsonl",root);
    if(n<0 || n>=(int)sizeof path)return;
    FILE* file=fopen(path,"a");
    if(file) {
        fprintf(file,"{\"key\":\"%016" PRIx64 "\",\"stage\":%d,\"area\":%d,\"view\":%d,\"room_state\":%d,\"warp\":%d,\"variant\":%d}\n",
                key,location[0],location[1],location[2],location[3],location[4],location[5]);
        fclose(file);
    }
}

static void dumpNative(uint64_t key)
{
    const char* root=getenv("PE2_DUMP_BACKGROUNDS");
    if(!root || !*root)return;
    char path[4352];
    if(!SDL_CreateDirectory(root) || snprintf(path,sizeof path,"%s/%016" PRIx64 ".rgb555",root,key)>=(int)sizeof path)return;
    FILE* file=fopen(path,"rb");
    if(file) { fclose(file);return; }
    file=fopen(path,"wb");
    if(!file)return;
    for(unsigned i=0;i<PE_BACKGROUND_PIXELS;i++) {
        fputc(nativeRows[i]&255,file);fputc(nativeRows[i]>>8,file);
    }
    int failed=ferror(file);if(fclose(file))failed=1;
    if(failed)remove(path);
    else fprintf(stderr,"[background] captured %016" PRIx64 "\n",key);
}

static int materialIsValid(const char* path,const PeBackgroundPack* pack,int checkNative,unsigned opaqueCells,const PeForegroundPack* foreground)
{
    SDL_Surface* image=SDL_LoadPNG(path);
    if(!image)return 0;
    SDL_Surface* rgba=SDL_ConvertSurface(image,SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(image);
    if(!rgba)return 0;
    int valid=rgba->w==16*68 && rgba->h==(int)((pack->cells+15)/16)*136;
    unsigned char contourCells[960]={0};
    if (foreground && foreground->background_key==UINT64_C(0x963487c0188714a3)) {
        for (unsigned i=0;i<foreground->count;i++) {
            const PeForegroundSource* source=&foreground->sources[i];
            if (source->source_id!=36 && source->source_id!=37 && source->source_id!=44) continue;
            unsigned count=((source->width+15)/16)*((source->height+15)/16);
            if (source->first_cell+count<=sizeof contourCells)
                memset(contourCells+source->first_cell,1,count);
        }
    }
    for(unsigned cell=0;cell<pack->cells && valid;cell++) {
        unsigned x=cell%16*68,y=cell/16*68;
        for(unsigned row=0;row<68 && valid && cell<opaqueCells && (cell>=sizeof contourCells || !contourCells[cell]);row++) {
            const unsigned char* pixels=(const unsigned char*)rgba->pixels+(y+row)*rgba->pitch+x*4;
            for(unsigned column=0;column<68;column++)if(pixels[column*4+3]!=255) {valid=0;break;}
        }
        if(checkNative) {
            /* Metadata and PNG can be replaced independently. Validate the
             * reference plane against the image actually decoded this frame,
             * rather than trusting a filename/key attached to another atlas.
             * Include gutters and every 4x sample: the GPU samples this plane
             * during native fallback, including black and STP source pixels. */
            unsigned columns=(unsigned)(pack->right-pack->left)/16;
            int sourceX=pack->left+(int)(cell%columns)*16;
            unsigned sourceY=cell/columns*16;
            unsigned referenceY=y+((pack->cells+15)/16)*68;
            for(unsigned row=0;row<68 && valid;row++) {
                unsigned py=(row<2?0:row>65?63:row-2)/4;
                const unsigned char* pixels=(const unsigned char*)rgba->pixels+(referenceY+row)*rgba->pitch+x*4;
                for(unsigned column=0;column<68;column++) {
                    unsigned px=(column<2?0:column>65?63:column-2)/4;
                    int inside=sourceX>=0 && sourceX<320;
                    uint16_t word=inside?nativeRows[(sourceY+py)*320+sourceX+px]:0;
                    const unsigned char* sample=pixels+column*4;
                    if(sample[3]!=(inside?255:0)) {valid=0;break;}
                    if(inside && (sample[0]!=(word&31)*255/31 ||
                       sample[1]!=((word>>5)&31)*255/31 || sample[2]!=((word>>10)&31)*255/31)) {valid=0;break;}
                }
            }
        }
    }
    SDL_DestroySurface(rgba);return valid;
}

#include "hd_release_material.inc"

static void preparePack(uint64_t key)
{
    if(previousKey==key && !memcmp(packLocation,location,sizeof packLocation))return;
    previousKey=key;
    movieAtlasReady=0;
    memcpy(packLocation,location,sizeof packLocation);
    /* One live background's atlas: room/view changes cannot accumulate GPU memory.
     * Missing/animated unmodified sources do not force an idle GPU wait. */
    if(packAvailable)Psyz_GpuResetSpriteAtlases();
    packAvailable=foregroundAvailable=nativeFallback=0;
    if(!packEnabled || !*packRoot)return;
    char path[4352];
    char stem[96];
    snprintf(stem,sizeof stem,"%016" PRIx64 "-%d-%d-%d-%d",key,location[0],location[1],location[2],location[3]);
    int n=snprintf(path,sizeof path,"%s/%s.pe2bg",packRoot,stem);
    if(n<0 || n>=(int)sizeof path)return;
    FILE* file=fopen(path,"rb");
    if(!file) {
        snprintf(stem,sizeof stem,"%016" PRIx64,key);
        n=snprintf(path,sizeof path,"%s/%s.pe2bg",packRoot,stem);
        if(n<0 || n>=(int)sizeof path)return;
        file=fopen(path,"rb");
    }
    if(!file)return;
    unsigned char metadata[PE_BACKGROUND_META_BYTES+1];
    size_t bytes=fread(metadata,1,sizeof metadata,file);
    int failed=ferror(file);fclose(file);
    if(failed || !peBackgroundParsePack(&currentPack,metadata,bytes,key)) {
        fprintf(stderr,"[background] invalid metadata for %016" PRIx64 "; using original\n",key);return;
    }
    n=snprintf(path,sizeof path,"%s/%s.png",packRoot,stem);
    if(n<0 || n>=(int)sizeof path)return;
    /* Verify atlas extent against metadata before the shared GPU loader sees it. */
    unsigned char pngHeader[24];
    file=fopen(path,"rb");
    int valid=0;
    if(file) {
        size_t got=fread(pngHeader,1,sizeof pngHeader,file);
        if(!fseek(file,0,SEEK_END)) {
            long encoded=ftell(file);
            valid=encoded>=24 && encoded<=64*1024*1024 &&
                  peBackgroundCheckPngHeader(pngHeader,got,&currentPack);
        }
        fclose(file);
    }
    if(!(valid && materialIsValid(path,&currentPack,1,currentPack.cells,NULL) && Psyz_GpuLoadSpriteAtlas(key,path)==1) &&
       !loadReleaseMaterial(path,key,&currentPack,NULL)) {
        fprintf(stderr,"[background] unavailable atlas for %016" PRIx64 "; using original\n",key);return;
    }
    packAvailable=1;
    fprintf(stderr,"[background] loaded %016" PRIx64 " span %d..%d\n",key,currentPack.left,currentPack.right);
    n=snprintf(path,sizeof path,"%s/%016" PRIx64 "-%d-%d-%d-%d.pe2fg",packRoot,key,location[0],location[1],location[2],location[3]);
    if(n<0 || n>=(int)sizeof path)return;
    file=fopen(path,"rb");if(!file)return;
    unsigned char foregroundMetadata[PE_FOREGROUND_PACK_HEADER+PE_FOREGROUND_MAX_SOURCES*PE_FOREGROUND_PACK_ENTRY+1];
    bytes=fread(foregroundMetadata,1,sizeof foregroundMetadata,file);failed=ferror(file);fclose(file);
    if(failed || !peForegroundParsePack(&foregroundPack,foregroundMetadata,bytes,key,location)) {
        fprintf(stderr,"[foreground] invalid metadata; using original sprites\n");return;
    }
    n=snprintf(path,sizeof path,"%s/%016" PRIx64 ".fg.png",packRoot,foregroundPack.atlas_key);
    if(n<0 || n>=(int)sizeof path)return;
    PeBackgroundPack dimensions={.cells=foregroundPack.cells};valid=0;file=fopen(path,"rb");
    if(file) {
        size_t got=fread(pngHeader,1,sizeof pngHeader,file);
        if(!fseek(file,0,SEEK_END)) {long encoded=ftell(file);valid=encoded>=24 && encoded<=64*1024*1024 && peBackgroundCheckPngHeader(pngHeader,got,&dimensions);}
        fclose(file);
    }
    const PeForegroundSource* extension = peBridgeSideExtension(&foregroundPack);
    if(!(valid && materialIsValid(path,&dimensions,0,extension ? extension->first_cell : dimensions.cells,&foregroundPack) && Psyz_GpuLoadSpriteAtlas(foregroundPack.atlas_key,path)==1) &&
       !loadReleaseMaterial(path,foregroundPack.atlas_key,&dimensions,&foregroundPack)) {
        fprintf(stderr,"[foreground] unavailable atlas; using original sprites\n");return;
    }
    foregroundAvailable=1;
    fprintf(stderr,"[foreground] loaded %u sources, %u cells\n",foregroundPack.count,foregroundPack.cells);
}

/* Re-present an unmodified MDEC image in the wide display plane. There is
 * deliberately no scenery in the side columns. The reference plane keeps
 * native VRAM authoritative, including opaque RGB555 zero backgrounds. */
static void prepareNativePack(uint64_t key)
{
    /* A failed build (no space for the temporary PNG, atlas upload refused) is not retried every frame. */
    static uint64_t failedKey;
    static int failed;
    if(packAvailable || (failed && failedKey==key))return;
    if(Psyz_VideoSetWidescreen(1)!=0)return;
    Psyz_VideoSetWidescreen(0);
    enum { columns=28, cells=columns*15, rows=(cells+15)/16, width=16*68, height=rows*136 };
    SDL_Surface* atlas=SDL_CreateSurface(width,height,SDL_PIXELFORMAT_RGBA32);
    if(!atlas)return;
    SDL_memset(atlas->pixels,0,(size_t)atlas->pitch*height);
    for(unsigned cell=0;cell<cells;cell++) {
        int x=(int)(cell%columns)*16-64,y=(int)(cell/columns)*16;
        for(int plane=0;plane<2;plane++)for(int v=0;v<68;v++)for(int u=0;u<68;u++) {
            int px=(u<2?0:u>65?63:u-2)/4;
            int py=(v<2?0:v>65?63:v-2)/4;
            unsigned char* dst=(unsigned char*)atlas->pixels+
                (cell/16*68+v+plane*rows*68)*atlas->pitch+(cell%16*68+u)*4;
            uint16_t word=x>=0 && x<320?nativeRows[(y+py)*320+x+px]:0;
            for(int c=0;c<3;c++)dst[c]=((word>>(c*5))&31)*255/31;
            dst[3]=!plane || (x>=0 && x<320)?255:0;
        }
    }
    /* The public atlas API takes a filename. Use a private temporary file,
     * remove it immediately after upload, and never install a generated pack. */
    char* directory=SDL_GetPrefPath("parasite-eve","parasite-eve-ii");
    char path[4352];
    int n=directory?snprintf(path,sizeof path,"%snative-wide-%" PRIu64 ".png",directory,SDL_GetTicksNS()):-1;
    SDL_free(directory);
    int loaded=0;
    if(n>0 && n<(int)sizeof path) {
        if(SDL_SavePNG(atlas,path))loaded=Psyz_GpuLoadSpriteAtlas(key,path)==1;
        remove(path); /* Also remove a partial file after a failed save. */
    }
    SDL_DestroySurface(atlas);
    if(loaded) {
        currentPack=(PeBackgroundPack){.key=key,.left=-64,.right=384,.cells=cells};
        packAvailable=nativeFallback=1;
        failed=0;
    } else {
        failed=1;failedKey=key;
    }
}

void peBackgroundDraw(const void* source,int columns,int buffer_y,int offset_y)
{
    materialPresented=0;
    if(!configured) {
        const char* root=getenv("PE2_HD_BACKGROUNDS");
        if(!packConfigurationSet)peBackgroundConfigurePack(root?root:"",1);
        Psyz_GpuRegisterCommandHandler(0xf8,selectAtlas,NULL);
        configured=1;
    }
    if(packDirty) {
        movieAtlasReady=0;
        if(packAvailable)Psyz_GpuResetSpriteAtlases();
        packAvailable=foregroundAvailable=nativeFallback=0;previousKey=0;packDirty=0;
    }
    /* Cropped transitions and movies do not claim static full-frame coverage. */
    if(!source || offset_y || (!peBackgroundGetWidescreen() && !(packEnabled && *packRoot) && !getenv("PE2_DUMP_BACKGROUNDS") && !getenv("PE2_DUMP_FRAME") && !getenv("PE2_SURVEY_TARGET") && !getenv("PE2_CAPTURE_FRAME_COUNT"))) {
        peBackgroundSetCoverage(buffer_y,0,320);return;
    }
    uint64_t key=peBackgroundCopyNative(nativeRows,source,columns);
    int slot=frameSlot(buffer_y);
    frameInfo[slot].info.key=key;memcpy(frameInfo[slot].info.location,location,sizeof location);
    if(observedKey!=key || locationDirty) {recordLocation(key);locationDirty=0;}
    if(observedKey!=key) {dumpNative(key);observedKey=key;}
    /* PsyZ's material plane is display-only above native resolution. At 1x,
     * enabling wide without that plane would expose an unsqueezed LoadImage. */
    if(nativeFrameRequired || Psyz_VideoGetInternalResolution()<2) {peBackgroundSetCoverage(buffer_y,0,320);return;}
    preparePack(key);
    int partial[4];
    if (streamGetPartialMovieRect(partial) &&
        (!packEnabled || !packAvailable || !peBackgroundGetWidescreen() ||
         !loadMovieMaterial(partial[0],partial[1],partial[2],partial[3]))) {
        peBackgroundSetCoverage(buffer_y,0,320);
        return;
    }
    if(!packAvailable && peBackgroundGetWidescreen())prepareNativePack(key);
    if(!packAvailable) { peBackgroundSetCoverage(buffer_y,0,320);return; }
    /* The arrival overlay supplies a scrolling 640-pixel background on top
     * of the blank view shared with several unrelated rooms. */
    int arrivalPanorama=foregroundAvailable && location[0]==1 && location[1]==1 &&
                        location[2]==15 && location[3]==1 && foregroundPack.count==3;
    int consolePanorama=foregroundAvailable && location[0]==4 && location[1]==47 &&
                        location[2]==20 && foregroundPack.count==3 && foregroundPack.sources[0].source_id==4000;
    int panorama=arrivalPanorama || consolePanorama;
    int wide=peBackgroundSetCoverage(buffer_y,panorama?-64:currentPack.left,
                                     panorama?384:currentPack.right);
    DRAWENV saved;
    GetDrawEnv(&saved);
    DISPENV display;GetDispEnv(&display);
    if((buffer_y!=0 && buffer_y!=272) || saved.clip.x || saved.clip.y!=buffer_y || saved.clip.w!=320 || saved.clip.h!=240 ||
       display.isrgb24 || display.disp.w!=320 || display.disp.h!=240 ||
       (display.screen.h && display.screen.h!=240) || display.screen.y<0 || display.screen.y>2) {
        peBackgroundSetCoverage(buffer_y,0,320);return;
    }
    /* In these shots the model or the animated lighting
     * continues onto the visible portion of the extended background. */
    int powerPlantAisle = location[0] == GAME_STAGE_SHELTER_NEO_ARK &&
                         (location[1] == GAME_AREA_NEO_ARK_POWER_PLANT_1 ||
                          location[1] == GAME_AREA_NEO_ARK_POWER_PLANT_2) &&
                         location[2] >= 2 && location[2] <= 6 && location[3] == 1;
    int substationAisle = location[0] == GAME_STAGE_SHELTER_NEO_ARK &&
                          location[1] == GAME_AREA_NEO_ARK_SUBSTATION &&
                          location[2] >= 4 && location[2] <= 8 && location[3] == 1;
    int submarineGallery = location[0] == GAME_STAGE_SHELTER_NEO_ARK &&
                           location[1] == GAME_AREA_NEO_ARK_SUBMARINE_GALLERY &&
                           location[2] >= 2 && location[2] <= 7 && location[3] == 1;
    int laboratoryLights = location[0] == GAME_STAGE_MINE_SHELTER &&
                           location[1] == GAME_AREA_SHELTER_B2_LABORATORY &&
                           location[2] >= 2 && location[2] <= 13 && location[2] != 11 && location[3] == 1;
    int mainCorridorWater = location[0] == GAME_STAGE_MINE_SHELTER &&
                            location[1] == GAME_AREA_SHELTER_B2_MAIN_CORRIDOR &&
                            ((location[2] >= 2 && location[2] <= 7) || location[2] == 9 || location[2] == 13) && location[3] == 1;
    int reservoirWater = location[0] == GAME_STAGE_MINE_SHELTER &&
                         location[1] == GAME_AREA_SHELTER_B4_RESERVOIR &&
                         location[2] >= 2 && location[2] <= 10;
    /* The native atlas pads the picture with black. Never project lights
     * or actors into those bars, even in views with authored HD extensions. */
    int widePolygons = wide && !nativeFallback && (mainCorridorWater || reservoirWater || key == UINT64_C(0xe72d18dfdfbaf5ee) ||
                                key == UINT64_C(0x055f76dd975ec103) || /* Dryfield motel room 2, actor in the doorway */
                                key == UINT64_C(0x8c2766a85e298256) || /* Akropolis observatory, creature at left edge */
                                key == UINT64_C(0x29d42e528099252c) || /* Akropolis observatory, lamp reflections */
                                key == UINT64_C(0x36704ca61eb72028) || /* Akropolis forked road, garden lamp */
                                key == UINT64_C(0x20e5f0747895e209) || /* Akropolis forked road, alternate garden lamp */
                                key == UINT64_C(0x963487c0188714a3) || /* Akropolis bridge, shadow beside the lion plinth */
                                key == UINT64_C(0x57f633678787d168) || /* Akropolis bridge, light behind railing */
                                key == UINT64_C(0xdcafb0844c027bbd) || /* Akropolis promenade, actor at the doorway */
                                key == UINT64_C(0x0a2b7244b945083c) || /* B1 main corridor, actor beside the ducts */
                                key == UINT64_C(0xaa79cd387883a6bb) || /* MIST parking, fluorescent lights */
                                key == UINT64_C(0x9b3f576093b4fdde) || /* MIST parking, cameras 5 and 18 */
                                key == UINT64_C(0xedd6d505b56a33c0) || /* MIST parking, camera 10 */
                                key == UINT64_C(0x40e255a5a2b550b7) || /* MIST parking, camera 11 */
                                key == UINT64_C(0xd0040685e7f6e7ae) || /* MIST parking, camera 14 */
                                key == UINT64_C(0x51993dd44e9122c0) || /* MIST parking, camera 18 */
                                key == UINT64_C(0x85eaa87823a7b858) || /* Cafeteria, camera 12 */
                                key == UINT64_C(0x5e136ea13eeeb86e) || /* Cafeteria, camera 18 */
                                key == UINT64_C(0x99b2268b4b311259) || /* Cafeteria, camera 20 */
                                key == UINT64_C(0x0add0ff91f44a1c6) ||
                                laboratoryLights || powerPlantAisle || substationAisle || submarineGallery ||
                                key == UINT64_C(0x616fbf43b7348ba7) ||
                                key == UINT64_C(0xbccb07702185edb7) ||
                                key == UINT64_C(0xdfd67ac4d8962587) ||
                                key == UINT64_C(0xd36994e085dc224e) ||
                                key == UINT64_C(0xabd5f44e29b7e523) ||
                                key == UINT64_C(0xd43f574a402db485) ||
                                key == UINT64_C(0xf72bb478cd034227) ||
                                key == UINT64_C(0x347bcaa10f6388fd) ||
                                key == UINT64_C(0x3c00ea8617d7804a) ||
                                key == UINT64_C(0x059f82accf023007) ||
                                key == UINT64_C(0x19914c4870c912c1) ||
                                key == UINT64_C(0x8b021b5291024930) ||
                                key == UINT64_C(0x80f4a2fff345d9b9) ||
                                key == UINT64_C(0xf5e87556c2f2c1e1) ||
                                key == UINT64_C(0xe46333e8362b17e1) ||
                                key == UINT64_C(0x1f980b9cedae3f11) ||
                                key == UINT64_C(0xf2594e0a2f28f6a3) ||
                                key == UINT64_C(0xd7606ca4f8533a35) ||
                                key == UINT64_C(0x47d42f51f11f61e1) ||
                                key == UINT64_C(0x7577b5738b161b3c) ||
                                ((location[0]==2 || location[0]==3) && location[1]==6 &&
                                 (location[2]==2 || location[2]==3)) ||
                                key == UINT64_C(0xaabe5dd8bb03b135) ||
                                key == UINT64_C(0x43d2e26a69189431) ||
                                key == UINT64_C(0x44f8cf025cdf6381) ||
                                key == UINT64_C(0xf440d0c6f833ebc2) ||
                                key == UINT64_C(0x02dec25293759773) ||
                                key == UINT64_C(0x7860264ed97e3a24) ||
                                key == UINT64_C(0x37a4b8e50653a3ca) ||
                                key == UINT64_C(0xb22260f6f6809f73) ||
                                key == UINT64_C(0x7915ff80bbfbc935) ||
                                key == UINT64_C(0xbd4765839cad9ce1) ||
                                key == UINT64_C(0x9007c87f39127f06) ||
                                key == UINT64_C(0x24779e9caafe73eb) ||
                                key == UINT64_C(0x1c55d3e6f2b09816) ||
                                key == UINT64_C(0x98eca08224c2c57f) ||
                                key == UINT64_C(0xc5e4a6fd27eccf0e) ||
                                key == UINT64_C(0x45c35f753cd0231a) ||
                                key == UINT64_C(0x8690fe54983509ee) ||
                                key == UINT64_C(0xd128c4378a343866) ||
                                key == UINT64_C(0x3bcdba71946b8af6) ||
                                key == UINT64_C(0x5eb61be60d74a2b0) ||
                                key == UINT64_C(0x3bee0cfcad7dc9e5) ||
                                key == UINT64_C(0x427fcd57d00c5432) ||
                                key == UINT64_C(0x7f36fbe4bd20a907) ||
                                key == UINT64_C(0x51df0c8155297630) ||
                                key == UINT64_C(0xf3de9971febbd91f) ||
                                key == UINT64_C(0x4bcf1661e63600d5) ||
                                key == UINT64_C(0x6721be75eeb71241) ||
                                key == UINT64_C(0xb025000e4fa2e7b2) ||
                                key == UINT64_C(0xaca424298bcbdc2c) ||
                                key == UINT64_C(0xe8e2986ba7c3b5f8) ||
                                key == UINT64_C(0x52ce6ba9345d58da) ||
                                key == UINT64_C(0xded2f9787b38a25f) ||
                                key == UINT64_C(0x7e4037536814bdef) ||
                                key == UINT64_C(0x3c59b36e4fdd59d0) ||
                                key == UINT64_C(0xd5e1c68d55ca089f) ||
                                key == UINT64_C(0xc352d436d8d591a6) ||
                                key == UINT64_C(0x33d427a78909a7c0) ||
                                key == UINT64_C(0x6638f2cd5949a03d) ||
                                key == UINT64_C(0xd979d49c772a3b34) ||
                                key == UINT64_C(0x9ed67aa1c65ce6c2) ||
                                key == UINT64_C(0xd0658473516c960c) ||
                                key == UINT64_C(0xc2d66d077bf62021) ||
                                key == UINT64_C(0xb2753a94e495a1a0) ||
                                key == UINT64_C(0x521a6b6aa0ca85eb) ||
                                key == UINT64_C(0x444a1ea081efccbf) ||
                                key == UINT64_C(0x5f19d7f0a6645b13) ||
                                key == UINT64_C(0xf947c7f62309fcc6) ||
                                key == UINT64_C(0xffc5e5b7cd49cc98) ||
                                key == UINT64_C(0x7a96dc8930b698b7) ||
                                key == UINT64_C(0xd551c90754123f37) ||
                                key == UINT64_C(0x7f7ef2c796593d7f) ||
                                key == UINT64_C(0x9ddb808160945976) ||
                                key == UINT64_C(0x9e3c1cc8dcc9492d) ||
                                key == UINT64_C(0x38c7451dce779f4d) ||
                                key == UINT64_C(0x4366c3eb5992dad8) ||
                                key == UINT64_C(0xa1c92f895524ad09) ||
                                key == UINT64_C(0x11a463e2736cb367) ||
                                key == UINT64_C(0x3732573b56af7965) ||
                                key == UINT64_C(0xb8fcb606230fc724) ||
                                key == UINT64_C(0x12bfd62c18d90bc5) ||
                                key == UINT64_C(0x5f1a5c1148432e71) ||
                                key == UINT64_C(0x1d7a457ed3906299) ||
                                key == UINT64_C(0xa6049e7455665270) ||
                                key == UINT64_C(0xe8ca6ce8b2d4623f) ||
                                key == UINT64_C(0xa509f6a24997e9a6) ||
                                key == UINT64_C(0x92f9bbb20e70bd59) ||
                                key == UINT64_C(0x219a84fb409716e3) ||
                                key == UINT64_C(0x7f2cf266a990df16) ||
                                key == UINT64_C(0x49b67e44e2ce724e) ||
                                key == UINT64_C(0x00c6ebfa46d15695) ||
                                key == UINT64_C(0x21e45dfdaa91b11f) ||
                                key == UINT64_C(0xa466853e4706714d) ||
                                key == UINT64_C(0x0ebcf04d045f28fd) ||
                                key == UINT64_C(0x800d3baf161e1541) ||
                                key == UINT64_C(0xed1802784cca0053) ||
                                key == UINT64_C(0xae878387fe1c15be) ||
                                key == UINT64_C(0x1013f2c00317d159) ||
                                key == UINT64_C(0x216991feed9bbd31) ||
                                key == UINT64_C(0x23093aa5c21e03e0) ||
                                key == UINT64_C(0xc46127cf07a3e088) ||
                                key == UINT64_C(0xf3632d0797a902d5) ||
                                key == UINT64_C(0x64aa050e263b6c62) ||
                                key == UINT64_C(0x82006a87cda6e121) ||
                                key == UINT64_C(0x61ccd39910414bf1) ||
                                key == UINT64_C(0xd1e8cd6be7a947c5) ||
                                key == UINT64_C(0x3965737eb01d7bb4) ||
                                key == UINT64_C(0xac06d2a46d38619b) ||
                                key == UINT64_C(0x407589de592becec) ||
                                key == UINT64_C(0x845f55c8bdae17e6) ||
                                key == UINT64_C(0xea28f659e97a23cb) ||
                                key == UINT64_C(0xf474d83f7272fead) ||
                                key == UINT64_C(0x2969efdfb221bb4a) ||
                                key == UINT64_C(0xbba53ec582c2654f) ||
                                key == UINT64_C(0x8c0615ebd5abd18f) ||
                                key == UINT64_C(0x712e0d79544bd818) ||
                                key == UINT64_C(0x5a77e97fa18305a9) ||
                                key == UINT64_C(0xfe8906ba05fcabdf) ||
                                key == UINT64_C(0x91442c8ae2941e03) ||
                                key == UINT64_C(0x20938c698a95aa3f) ||
                                key == UINT64_C(0xca7aa19169f9e778) ||
                                key == UINT64_C(0x1a7d5898be3d7fd8) ||
                                key == UINT64_C(0x5795c0dfb3ebbf74) ||
                                key == UINT64_C(0xec8e7706e53517f1) ||
                                key == UINT64_C(0xefb38bdc91a3f3a4) ||
                                key == UINT64_C(0x5decd98345844426) ||
                                key == UINT64_C(0x41826a7fd18801b3) ||
                                key == UINT64_C(0xd3ef6d6df39ea5ce) ||
                                /* Dryfield night gas station: foreground beside the ammunition box. */
                                key == UINT64_C(0xff08f7fb070b0817) ||
                                key == UINT64_C(0xa7a2528291398ee6) ||
                                neoArkSurfaceWaterPlate(key) ||
                                /* Akropolis bridge: water beneath the two lion statues. */
                                (key == UINT64_C(0x1c6929d514001ea6) && foregroundAvailable && peBridgeSideExtension(&foregroundPack)) ||
                                key == UINT64_C(0x31daffe3cde8b021) ||
                                key == UINT64_C(0xda701e2447c12fde) ||
                                /* B1 freezer: floor mist in views 2 through 7. */
                                key == UINT64_C(0x517ab99db12b8ff1) ||
                                key == UINT64_C(0xca614c49b3dfa675) ||
                                key == UINT64_C(0x9b193b8ea9497a0e) ||
                                key == UINT64_C(0x326114c471f46412) ||
                                key == UINT64_C(0x49c072101c5c24bd) ||
                                key == UINT64_C(0x9b29f508826f49e6) ||
                                key == UINT64_C(0x97ec98bc51dcb863));
    Psyz_VideoSetWidescreenNativePolygons(!widePolygons);
    unsigned cell=0,used=0;
    void* first=NULL;
    void* previous=NULL;
    for(int y=0;y<240;y+=16)for(int x=currentPack.left;x<currentPack.right;x+=16,cell++) {
        if(!wide && (x<0 || x>=320))continue;
        BackgroundTile* tile=&tilePackets[used++];
        int sourceX=x<0 || x>=320?0:x;
        setDrawTPage(&tile->mode,0,0,getTPage(2,0,sourceX&~255,buffer_y&~255));
        setlen(&tile->selection,3);
        tile->selection.words[0]=0xf8800000u|cell;
        tile->selection.words[1]=(uint32_t)key;
        tile->selection.words[2]=(uint32_t)(key>>32);
        setSprt16(&tile->sprite);setRGB0(&tile->sprite,128,128,128);
        setXY0(&tile->sprite,x-saved.ofs[0],y+buffer_y-saved.ofs[1]);
        tile->sprite.u0=sourceX&255;tile->sprite.v0=(buffer_y&255)+y;tile->sprite.clut=0;
        if(previous)catPrim(previous,&tile->mode);else first=&tile->mode;
        catPrim(&tile->mode,&tile->selection);catPrim(&tile->selection,&tile->sprite);
        previous=&tile->sprite;
    }
    setDrawTPage(&restorePacket,saved.dfe,saved.dtd,saved.tpage);
    if(previous)catPrim(previous,&restorePacket);
    termPrim(&restorePacket);
    if(!wide && first) {
        /* A direct LoadImage background is opaque even at RGB555 zero. The
         * normal texture path would turn those pixels into black pinholes.
         * Use PsyZ's existing material-only plane; a 321-pixel scissor
         * keeps WidescreenDraw false at the original frame height, without
         * needlessly marking unrelated CLUT rows as drawn. Neither buffer
         * gets squeezed. The
         * temporary switch is completely drained/restored before room OTs. */
        RECT broad={saved.clip.x,saved.clip.y,saved.clip.w+1,saved.clip.h},original=saved.clip;
        SetDrawArea(&opaqueClipPacket,&broad);SetDrawArea(&opaqueRestorePacket,&original);
        catPrim(&opaqueClipPacket,first);first=&opaqueClipPacket;
        termPrim(&opaqueRestorePacket);
        DrawSync(0);Psyz_VideoSetWidescreen(1);
    }
    /* One FIFO submission preserves atlas selection per sprite and avoids a
     * separate GPU submission/transfer allocation for every single tile. */
    DISPENV savedDisplay;unsigned renderHeight=beginWideRender(wide && first,&savedDisplay);
    if(first)DrawOTag(first);
    DrawSync(0);
    endWideRender(renderHeight,&savedDisplay);
    if(!wide && first) {
        Psyz_VideoSetWidescreen(0);
        /* Restoring E4h inside the same list would classify queued vertices
         * using the restored narrow area before its flush. Drain first. */
        DrawPrim(&opaqueRestorePacket);DrawSync(0);peBackgroundSetCoverage(buffer_y,0,320);
    }
    if(first)materialPresented=1;
    wideBackgroundTiles=wide ? used : 0;
}

/* Stream transfers update native VRAM after the background has been drawn.
 * Replay the display-only tiles using the current decoded movie as a colour
 * difference against the authored still. The native movie and OT stay intact. */
static int loadMovieMaterial(int x,int y,int w,int h)
{
    int rect[]={x,y,w,h};
    if(!movieAtlasReady || memcmp(rect,movieRect,sizeof rect)) {
        memcpy(movieRect,rect,sizeof rect);
        movieAtlasReady=-1;
        char path[4352];
        int n=snprintf(path,sizeof path,"%s/%016" PRIx64 "-%d-%d-%d-%d.movie.png",
                       packRoot,currentPack.key,x,y,w,h);
        if(n<0 || n>=(int)sizeof path)return 0;
        FILE* f=fopen(path,"rb");
        unsigned char header[24];
        int full=f && fread(header,1,sizeof header,f)==sizeof header && peBackgroundCheckPngHeader(header,sizeof header,&currentPack);
        if(f)fclose(f);
        movieAtlasKey=~currentPack.key ^ ((uint64_t)x<<48) ^ ((uint64_t)y<<32) ^
                      ((uint64_t)w<<16) ^ (unsigned)h;
        if(!movieAtlasKey || movieAtlasKey==currentPack.key ||
           (foregroundAvailable && movieAtlasKey==foregroundPack.atlas_key))return 0;
        if((full && Psyz_GpuLoadSpriteAtlas(movieAtlasKey,path)==1) ||
           loadReleaseMaterial(path,movieAtlasKey,&currentPack,NULL))movieAtlasReady=1;
    }
    return movieAtlasReady==1;
}

void peBackgroundPresentMovie(int bufferY,int x,int y,int w,int h)
{
    if(!materialPresented || !wideBackgroundTiles || !packEnabled ||
       !peBackgroundGetWidescreen() || (bufferY!=0 && bufferY!=272) ||
       frameInfo[frameSlot(bufferY)].info.key!=currentPack.key ||
       x<0 || y<0 || w<=0 || h<=0 || x+w>320 || y+h>240)return;
    if(!loadMovieMaterial(x,y,w,h))return;
    for(unsigned i=0;i<wideBackgroundTiles;i++) {
        tilePackets[i].selection.words[0]=0xf8c00000u|i;
        tilePackets[i].selection.words[1]=(uint32_t)movieAtlasKey;
        tilePackets[i].selection.words[2]=(uint32_t)(movieAtlasKey>>32);
    }
    DISPENV display;
    unsigned height=beginWideRender(1,&display);
    DrawOTag((OT_TYPE*)&tilePackets[0].mode);
    DrawSync(0);
    endWideRender(height,&display);
}

/* Insert HD tiles after the original texture sprite, in its own OT slot.
 * The native sprite remains available to framebuffer reads and classic mode. */
void peBackgroundQueueMovieTiles(void* slot, int buffer, int x, int y, int w, int h)
{
    static BackgroundTile movieTiles[2][480];
    if (!materialPresented || !wideBackgroundTiles || !packEnabled ||
        !peBackgroundGetWidescreen() || (unsigned)buffer > 1 ||
        x < 0 || y < 0 || w <= 0 || h <= 0 || x+w > 320 || y+h > 240 ||
        ((w|h)&15) || !loadMovieMaterial(x,y,w,h))
        return;

    unsigned columns=(currentPack.right-currentPack.left)/16;
    for (int v=0; v<h; v+=16) for (int u=0; u<w; u+=16) {
        unsigned cell=(y+v)/16*columns+(x+u-currentPack.left)/16;
        BackgroundTile* tile=&movieTiles[buffer][v/16*(w/16)+u/16];
        setSprt16(&tile->sprite);
        setRGB0(&tile->sprite,128,128,128);
        setXY0(&tile->sprite,x+u-160,y+v-120);
        tile->sprite.u0=u; tile->sprite.v0=v; tile->sprite.clut=0;
        setlen(&tile->selection,3);
        tile->selection.words[0]=0xf8c00000u|cell;
        tile->selection.words[1]=(uint32_t)movieAtlasKey;
        tile->selection.words[2]=(uint32_t)(movieAtlasKey>>32);
        addPrim((OT_TYPE*)slot,&tile->sprite);
        addPrim((OT_TYPE*)slot,&tile->selection);
    }
}

/* Opt-in settled survey or transient checkpoint. Ordinary gameplay skips both. */
void peBackgroundEndFrame(int buffer_y,int field_frame,unsigned game_tick,unsigned vsync_count,
                          const PeBackgroundSimulationState* simulation)
{
    static int initialized,enabled,matchingFrames,settleFrames=30;
    static PeBackgroundCaptureTarget surveyTarget,checkpointTarget;
    static int checkpointTargetPresent;
    static unsigned checkpointFrame;
    static char root[4096];
    if(!initialized) {
        const char* target=getenv("PE2_SURVEY_TARGET");
        const char* output=getenv("PE2_SURVEY_OUTPUT");
        const char* settle=getenv("PE2_SURVEY_SETTLE_FRAMES");
        const char* checkpoint=getenv("PE2_CAPTURE_FRAME_COUNT");
        const char* uiCheckpoint=getenv("PE2_CAPTURE_UI_FRAME");
        if(!checkpoint)checkpoint=uiCheckpoint;
        const char* checkpointOutput=getenv("PE2_CAPTURE_OUTPUT");
        const char* captureTarget=getenv("PE2_CAPTURE_TARGET");
        if(settle) {char* end;long value=strtol(settle,&end,10);if(*settle && !*end && value>=30 && value<=36000)settleFrames=(int)value;}
        if(target && output && strlen(output)<sizeof root &&
           peBackgroundParseCaptureTarget(target,&surveyTarget)) {
            strcpy(root,output);enabled=1;
        }
        /* A transient checkpoint is deliberately a different evidence format.
         * It must never satisfy the settled-view survey's 30-frame gate. */
        if(!target && checkpoint && checkpointOutput && *checkpointOutput && strlen(checkpointOutput)<sizeof root) {
            char* end;unsigned long long value=strtoull(checkpoint,&end,10);
            if(*checkpoint && strlen(checkpoint)<=10 && strspn(checkpoint,"0123456789")==strlen(checkpoint) && !*end && value>0 && value<=UINT32_MAX) {
                if(captureTarget && !peBackgroundParseCaptureTarget(captureTarget,&checkpointTarget)) {
                    fprintf(stderr,"[capture] invalid PE2_CAPTURE_TARGET; checkpoint disabled\n");
                } else {
                    checkpointTargetPresent=captureTarget!=NULL;
                    checkpointFrame=(unsigned)value;strcpy(root,checkpointOutput);enabled=uiCheckpoint?3:2;
                }
            }
        }
        initialized=1;
    }
    if(!enabled)return;
    PeBackgroundFrameInfo info={0};
    if(enabled==2 || enabled==3) {
        if(!simulation || (enabled==3?simulation->ui_frame:simulation->frame_count)!=checkpointFrame ||
           (enabled!=3 && !peBackgroundGetFrameInfo(buffer_y,&info)) ||
           (checkpointTargetPresent && !peBackgroundCaptureMatchesTarget(&checkpointTarget,&info)))return;
        if(enabled==3)memcpy(info.location,location,sizeof location);
        matchingFrames=0;
    } else {
        if(!field_frame || !simulation || !peBackgroundGetFrameInfo(buffer_y,&info) ||
           !peBackgroundCaptureMatchesTarget(&surveyTarget,&info)) {matchingFrames=0;return;}
        if(++matchingFrames<settleFrames)return;
    }
    DrawSync(0);
    /* PE2 displays the opposite buffer while drawing. This diagnostic exits
     * after capture: present the completed draw buffer so pixels, OT state,
     * native VRAM and reported source all describe the very same frame. */
    DISPENV savedDisplay,captureDisplay;GetDispEnv(&savedDisplay);captureDisplay=savedDisplay;
    captureDisplay.disp.y=buffer_y;PutDispEnv(&captureDisplay);DrawSync(0);
    int w=0,h=0;
    unsigned char* rgb=Psyz_VideoAllocRenderedFrame(&w,&h);
    if(!rgb)exit(2);
    size_t nonzero=0;
    for(size_t i=0;i<(size_t)w*h*3;i++)nonzero+=rgb[i]!=0;
    if(!nonzero) {free(rgb);PutDispEnv(&savedDisplay);return;} /* Never accept the initial blackout. */
    uint16_t* vram=malloc(1024*512*2);
    if(!vram || !SDL_CreateDirectory(root))exit(2);
    RECT all={0,0,1024,512};StoreImage(&all,(u_long*)vram);DrawSync(0);
    char path[4352];
    snprintf(path,sizeof path,"%s/frame.ppm",root);
    FILE* file=fopen(path,"wb");if(!file)exit(2);
    fprintf(file,"P6\n%d %d\n255\n",w,h);fwrite(rgb,3,(size_t)w*h,file);
    int failed=ferror(file);if(fclose(file))failed=1;
    snprintf(path,sizeof path,"%s/vram.bin",root);file=fopen(path,"wb");if(!file)exit(2);
    for(unsigned i=0;i<1024*512;i++) {fputc(vram[i]&255,file);fputc(vram[i]>>8,file);}
    failed|=ferror(file);if(fclose(file))failed=1;
    free(rgb);free(vram);if(failed)exit(2);
    if(gpuAuditEnabled==1 && !writeGpuAudit(root,buffer_y,&info))exit(2);
    snprintf(path,sizeof path,"%s/report.json",root);file=fopen(path,"w");if(!file)exit(2);
    fprintf(file,"{\"format\":\"%s\",\"matched_frames\":%d,\"key\":\"%016" PRIx64 "\",\"location\":[%d,%d,%d,%d,%d,%d],\"width\":%d,\"height\":%d,\"buffer_y\":%d,\"foreground_replacements\":%u,\"draw_frame\":%u,\"game_tick\":%u,\"vsync_count\":%u,\"simulation_state\":{\"anim_frame\":%u,\"frame_count\":%u,\"loop_count\":%u,\"loop_ticks\":%u,\"random_lcg\":%u,\"random_bios\":%u},\"player_root\":",
            enabled==3?"pe2-ui-frame-checkpoint-v1":enabled==2?"pe2-frame-checkpoint-v1":"pe2-static-view-survey-v3",matchingFrames,info.key,info.location[0],info.location[1],info.location[2],info.location[3],info.location[4],info.location[5],w,h,buffer_y,foregroundDrawn,drawFrameIndex,game_tick,vsync_count,
            simulation->anim_frame,simulation->frame_count,simulation->loop_count,simulation->loop_ticks,simulation->random_lcg,simulation->random_bios);
    if(simulation->player_root_valid) {
        fputc('[',file);
        for(unsigned i=0;i<12;i++)fprintf(file,"%s%" PRId32,i?",":"",simulation->player_root[i]);
        fputc(']',file);
    } else fputs("null",file);
    fprintf(file,",\"ui_frame\":%u",simulation->ui_frame);
    fprintf(file,",\"player_pose\":{\"parts\":%u,\"local\":\"%016" PRIx64 "\",\"composed\":\"%016" PRIx64 "\",\"view\":\"%016" PRIx64 "\"},",
        simulation->player_parts,simulation->player_pose_hash,simulation->player_composed_hash,simulation->view_hash);
    fprintf(file,"\"models_complete\":%s,\"models\":[",simulation->models_complete?"true":"false");
    for(unsigned i=0;i<simulation->model_count;i++) {
        const PeBackgroundModelState* model=&simulation->models[i];
        fprintf(file,"%s{\"parts\":%u,\"flags\":%u,\"root\":[%" PRId32 ",%" PRId32 ",%" PRId32 "],\"local\":\"%016" PRIx64 "\",\"composed\":\"%016" PRIx64 "\"}",
            i?",":"",model->parts,model->flags,model->root_translation[0],model->root_translation[1],model->root_translation[2],model->local_hash,model->composed_hash);
    }
    fputs("]}\n",file);
    failed=ferror(file);if(fclose(file))failed=1;
    if(failed) {remove(path);exit(2);}
    fprintf(stderr,"[survey] captured %d/%d/%d room %d key %016" PRIx64 "\n",info.location[0],info.location[1],info.location[2],info.location[3],info.key);
    exit(0);
}
