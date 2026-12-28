/* Downloadable packs contain only the authored half of an atlas. Rebuild the
 * fallback half at load time from the disc-backed scene and its live CLUTs. */
static unsigned releaseTexel(const PeForegroundSource* s,const uint16_t* vram,unsigned x,unsigned y)
{
    unsigned u=(s->u+x)&255,v=(s->v+y)&255,depth=(s->tpage>>7)&3;
    unsigned px=(s->tpage&15)*64+(u>>(2-depth)),py=((s->tpage>>4)&1)*256+v;
    unsigned word=vram[py*1024+(px&1023)];
    if(depth==2)return word;
    unsigned bits=depth==1?8:4,mask=(1u<<bits)-1;
    unsigned index=(word>>((u&((16/bits)-1))*bits))&mask;
    return vram[(s->clut>>6)*1024+(((s->clut&63)*16+index)&1023)];
}

/* Pack 0.1.0 painted the MIST trunk outside the game's occlusion mask
 * and replaced the first-aid crosses. Only skip this exact WebP. A corrected
 * pack or a local replacement for the same camera must remain usable. */
static int mismatchedParkingArt(const char* path)
{
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info) || info.size != 378792) return 0;
    size_t size = 0;
    void* bytes = SDL_LoadFile(path, &size);
    int match = bytes && size == info.size && SDL_crc32(0, bytes, size) == 0x3776a258u;
    SDL_free(bytes);
    return match;
}

static int loadReleaseMaterial(const char* original,uint64_t key,const PeBackgroundPack* bg,const PeForegroundPack* fg)
{
    char path[4384];size_t length=strlen(original);
    if(length<4 || length+sizeof(".material.png")>=sizeof path)return 0;
    /* The shared PsyZ loader combines PE1-style WebP and lossless PNG planes. */
    unsigned rows=(bg->cells+15)/16;
    snprintf(path,sizeof path,"%.*s.ref.png",(int)(length-4),original);
    FILE* reference=fopen(path,"rb");
    if(reference) {
        unsigned char hdr[24];
        int ok=fread(hdr,1,sizeof hdr,reference)==sizeof hdr && !memcmp(hdr,"\x89PNG\r\n\x1a\n",8) &&
               hdr[16]==0 && hdr[17]==0 && hdr[18]==4 && hdr[19]==64 &&
               hdr[20]==0 && hdr[21]==0 && (hdr[22]*256u+hdr[23])==rows*68;
        fclose(reference);
        snprintf(path,sizeof path,"%.*s.webp",(int)(length-4),original);
        if (!fg && key == UINT64_C(0x9b3f576093b4fdde) && mismatchedParkingArt(path)) {
            fprintf(stderr, "[background] using the original MIST parking view for pack 0.1.0\n");
            return 0;
        }
        if(ok && Psyz_GpuLoadSpriteAtlas(key,path)==1)return 1;
    }
    snprintf(path,sizeof path,"%.*s.material.png",(int)(length-4),original);
    FILE* file=fopen(path,"rb");if(!file)return 0;
    unsigned char header[24];
    unsigned height=((bg->cells+15)/16)*68;
    int valid=fread(header,1,24,file)==24 && !memcmp(header,"\x89PNG\r\n\x1a\n",8);
    fclose(file);
    if(!valid || header[16]!=0 || header[17]!=0 || header[18]!=4 || header[19]!=64 ||
       header[20]!=0 || header[21]!=0 || ((unsigned)header[22]*256+header[23])!=height)return 0;
    SDL_Surface* material=SDL_LoadPNG(path);
    if(!material)return 0;
    SDL_Surface* atlas=SDL_CreateSurface(1088,height*2,SDL_PIXELFORMAT_RGBA32);
    SDL_SetSurfaceBlendMode(material,SDL_BLENDMODE_NONE);
    valid=atlas && SDL_BlitSurface(material,NULL,atlas,NULL);
    SDL_DestroySurface(material);
    uint16_t* vram=NULL;
    if(valid && fg) {
        vram=SDL_malloc(1024*512*sizeof *vram);
        RECT rect={0,0,1024,512};
        valid=vram && StoreImage(&rect,(u_long*)vram)>=0;
        if(valid)DrawSync(0);
    }
    unsigned source=0;
    for(unsigned cell=0;valid && cell<bg->cells;cell++) {
        unsigned char tile[16][16][4];
        if(fg)while(source+1<fg->count && fg->sources[source+1].first_cell<=cell)source++;
        for(unsigned y=0;y<16;y++)for(unsigned x=0;x<16;x++) {
            unsigned word=0,alpha=255;
            if(fg) {
                const PeForegroundSource* s=&fg->sources[source];
                unsigned col=(s->width+15)/16,t=cell-s->first_cell,dx=(t%col)*16,dy=(t/col)*16;
                if(s->inset){dx=SDL_min(dx,s->width-16);dy=SDL_min(dy,s->height-16);}
                if(dx+x<s->width && dy+y<s->height)word=releaseTexel(s,vram,dx+x,dy+y);
            } else {
                unsigned col=(bg->right-bg->left)/16;
                int sx=bg->left+(int)(cell%col)*16+(int)x;
                if(sx>=0 && sx<320)word=nativeRows[(cell/col*16+y)*320+sx];
                else alpha=0;
            }
            for(unsigned c=0;c<3;c++)tile[y][x][c]=((word>>(c*5))&31)*255/31;
            tile[y][x][3]=alpha;
        }
        for(unsigned y=0;y<68;y++){
            unsigned char* dst=(unsigned char*)atlas->pixels+(height+cell/16*68+y)*atlas->pitch+cell%16*68*4;
            unsigned sy=(unsigned)SDL_clamp((int)y-2,0,63)/4;
            for(unsigned x=0;x<68;x++)memcpy(dst+x*4,tile[sy][(unsigned)SDL_clamp((int)x-2,0,63)/4],4);
        }
    }
    SDL_free(vram);
    int loaded=0;
    if(valid) {
        char* pref=SDL_GetPrefPath("parasite-eve","parasite-eve-ii");
        int n=pref?snprintf(path,sizeof path,"%shd-%" PRIu64 "-%p.bmp",pref,SDL_GetTicksNS(),(void*)atlas):-1;
        SDL_free(pref);
        if(n>0 && n<(int)sizeof path) {
            if(SDL_SaveBMP(atlas,path))loaded=Psyz_GpuLoadSpriteAtlas(key,path)==1;
            remove(path);
        }
    }
    SDL_DestroySurface(atlas);return loaded;
}
