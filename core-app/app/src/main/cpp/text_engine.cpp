#include "text_engine.hpp"
#include "diag.hpp"
#include "core.hpp"
#include "glyph_sdf.hpp"
#include "label_colour.hpp"
#include <android/bitmap.h>
#include <android/asset_manager_jni.h>
#include <android/imagedecoder.h>
#include <chrono>
#include <map>
#include <condition_variable>
#include <deque>
#include <thread>
#include <pthread.h>
#include <atomic>
#include <codecvt>
#include <cmath>
#include <cstring>
#include <future>
#include <locale>
#include <mutex>
#include <set>
#include <sstream>
#include <unordered_map>

namespace iosmaps::core {
namespace {
JavaVM* vm=nullptr; jclass platform=nullptr;jobject textAssets=nullptr;
jmethodID bootMethod=nullptr,appearanceMethod=nullptr,rasterMethod=nullptr,shieldMethod=nullptr,badgeMethod=nullptr;
jmethodID shapeMethod=nullptr,glyphMethod=nullptr,bitmapClose=nullptr,iconColourMethod=nullptr,artworkMethod=nullptr;
AAssetManager* artworkAssets=nullptr;   // item 9: native artwork sheets (same AssetManager as textAssets)
jfieldID bitmapLow=nullptr,bitmapHigh=nullptr,bitmapMetrics=nullptr;
int sourceStyleCount=0;
int rasterPadding=0;
std::atomic<std::size_t> rasterCount{0};
std::atomic<std::size_t> wordCount{0},artworkCount{0},lookCount{0},retainedBytes{0},iconInkRows{0};
struct Environment {
    JNIEnv* env=nullptr;bool attached=false;
    Environment(){if(vm->GetEnv(reinterpret_cast<void**>(&env),JNI_VERSION_1_6)!=JNI_OK){
        // Item 18 (phone 8d2d437 13:30Z "threads cpu %": an unnamed Thread-16 at 65-70 %, core-label never listed): a NULL
        // attach name makes ART rename the native thread "Thread-N"; keep the worker's own name so the CPU report shows it.
        char name[16]={};pthread_getname_np(pthread_self(),name,sizeof name);
        JavaVMAttachArgs args{JNI_VERSION_1_6,name[0]?name:nullptr,nullptr};
        if(vm->AttachCurrentThread(&env,&args)!=JNI_OK)throw std::runtime_error("text JNI attach");attached=true;}}
    ~Environment(){if(attached)vm->DetachCurrentThread();}
};
// Purpose: avoid detaching the label worker between tiles while ART is sampling methods.
// Invocation: first JNI use on each load, label or glyph thread, after initTextBridge.
// Contract: each thread owns its JNIEnv. Only attachments made here detach at thread exit.
// Tile and glyph local frames still release references after each job, including failures.
// Verification: TourTest.sampleMainThread must reach PROFILE_END without the Build 68 abort.
JNIEnv* workerEnv(){
    thread_local Environment attachment;
    return attachment.env;
}
void checked(JNIEnv* e,const char* operation){if(e->ExceptionCheck()){e->ExceptionDescribe();e->ExceptionClear();throw std::runtime_error(operation);}}
jstring managed(JNIEnv* e,const std::string& value){
    const auto utf16=std::wstring_convert<std::codecvt_utf8_utf16<char16_t>,char16_t>{}.from_bytes(value);
    auto s=e->NewString(reinterpret_cast<const jchar*>(utf16.data()),static_cast<jsize>(utf16.size()));checked(e,"text UTF16 allocation");return s;
}
// Purpose: coalesce each process key without a global word lock or duplicate platform shaping.
// Invocation: concurrent tile preparations. Contract: shard map lock only installs a shared future; Android work
// executes outside that lock, so unrelated words proceed concurrently. Failed/null results are retained explicitly.
template<class T> struct Cache {
    struct Shard { std::mutex lock;std::unordered_map<std::string,std::shared_future<std::shared_ptr<const T>>> values; };
    std::array<Shard,64> shards;
    template<class Factory> std::shared_ptr<const T> get(const std::string& key,Factory factory,bool& created){
        auto& shard=shards[std::hash<std::string>{}(key)%shards.size()];
        std::shared_ptr<std::promise<std::shared_ptr<const T>>> producer;
        std::shared_future<std::shared_ptr<const T>> future;
        {std::lock_guard<std::mutex> guard(shard.lock);auto it=shard.values.find(key);
            if(it!=shard.values.end())future=it->second;
            else {producer=std::make_shared<std::promise<std::shared_ptr<const T>>>();future=producer->get_future().share();shard.values.emplace(key,future);}}
        created=bool(producer);
        if(producer){try{producer->set_value(factory());}catch(...){producer->set_exception(std::current_exception());}}
        return future.get();
    }
    // Android onTrimMemory (memory list item 2): forget every completed entry; values still referenced by tiles stay alive
    // through those references and a later miss rebuilds the entry. In-flight producers keep their own future copies.
    std::size_t clear(){std::size_t n=0;for(auto& shard:shards){std::lock_guard<std::mutex> guard(shard.lock);n+=shard.values.size();shard.values.clear();}return n;}
};
Cache<Word> artworkImages;Cache<TextLooks> appearances;Cache<std::array<float,2>> roadIntervals;Cache<LabelRanks> labelRanks;Cache<ArrowLook> arrowLooks;
// Purpose: share live shaped metadata without pinning every name visited in the process. The last kKept names per shard stay a while longer:
// every whole zoom step prepares a tile's names anew, and 61 % of all shaping was names shaped before (phone log 2026-12-25). OURS: 8192 names.
// Invocation: tile preparation. Contract: shard-local in-flight coalescing; weak completed entries and periodic
// expired-key pruning. Images never enter this cache. Verification: Actions glyph and live-run cost receipts.
struct Runs {
    static constexpr std::size_t kKept=128;
    struct Entry { std::weak_ptr<const Word> value;std::shared_future<std::shared_ptr<const Word>> pending; };
    struct Shard { std::mutex mutex;std::unordered_map<std::string,Entry> entries;unsigned misses=0;
        std::array<std::shared_ptr<const Word>,kKept> kept;std::size_t next=0; };
    std::array<Shard,64> shards;
    template<class Factory> std::shared_ptr<const Word> get(const std::string& key,Factory factory,bool& made){
        auto& shard=shards[std::hash<std::string>{}(key)%shards.size()];
        std::shared_ptr<std::promise<std::shared_ptr<const Word>>> producer;
        std::shared_future<std::shared_ptr<const Word>> pending;
        {std::lock_guard<std::mutex> guard(shard.mutex);auto& entry=shard.entries[key];
            if(auto live=entry.value.lock()){made=false;return live;}
            if(entry.pending.valid())pending=entry.pending;
            else {producer=std::make_shared<std::promise<std::shared_ptr<const Word>>>();pending=producer->get_future().share();entry.pending=pending;}}
        made=bool(producer);
        if(producer){try{auto value=factory();
                {std::lock_guard<std::mutex> guard(shard.mutex);auto& entry=shard.entries.at(key);entry.value=value;entry.pending={};shard.kept[shard.next++%kKept]=value;
                    if(++shard.misses%32==0)for(auto i=shard.entries.begin();i!=shard.entries.end();)
                        if(i->second.value.expired()&&!i->second.pending.valid())i=shard.entries.erase(i);else ++i;}
                producer->set_value(std::move(value));
            }catch(...){producer->set_exception(std::current_exception());std::lock_guard<std::mutex> guard(shard.mutex);shard.entries.erase(key);}}
        return pending.get();
    }
    void forget(){for(auto& shard:shards){std::lock_guard<std::mutex> guard(shard.mutex);shard.kept.fill({});}}   // onTrimMemory; names in use stay with their tiles
} runs;

std::shared_ptr<const Word> shapeRun(JNIEnv* e,const std::string& key,int font,float stretch,const std::string& text,bool upper,int pointBucket,int wrap,bool& made,float expansion,float lineFactor){
    return runs.get(key,[&]()->std::shared_ptr<const Word>{
        auto input=managed(e,text);auto packet=e->CallStaticObjectMethod(platform,shapeMethod,font,stretch,input,upper?JNI_TRUE:JNI_FALSE,pointBucket,wrap,expansion,lineFactor);
        e->DeleteLocalRef(input);checked(e,"platform shape run");if(!packet)return {};
        const auto size=e->GetDirectBufferCapacity(packet);const auto* data=static_cast<const std::uint8_t*>(e->GetDirectBufferAddress(packet));
        if(!data||size<32)throw std::runtime_error("run metadata header");
        auto u32=[&](unsigned off){std::uint32_t v;std::memcpy(&v,data+off,4);return v;};
        auto f32=[&](unsigned off){float v;std::memcpy(&v,data+off,4);if(!std::isfinite(v))throw std::runtime_error("run float");return v;};
        const auto count=u32(4),cuts=u32(8);
        if(u32(0)!=0x314e5552||count<1||count>4096||cuts<2||cuts>4097||size!=32+cuts*4ull+count*16ull||u32(28)<1||u32(28)>4096)
            throw std::runtime_error("run metadata bounds");
        auto out=std::make_shared<Word>();out->key=key;out->stretch=stretch;out->advance=f32(12);out->lineHeight=f32(16);
        out->baseline=f32(20);out->height=int(std::ceil(out->lineHeight));out->lines=u32(28);
        if(out->advance<=0||out->lineHeight<=0||out->lineHeight/out->lines>256)throw std::runtime_error("run metrics");
        for(unsigned i=0;i<cuts;++i){const auto cut=f32(32+i*4);
            if(cut<0||(!out->cuts.empty()&&cut<=out->cuts.back()))throw std::runtime_error("run cuts");out->cuts.push_back(cut);}
        if(out->cuts.front()!=0||std::abs(out->cuts.back()-out->advance)>.01f)throw std::runtime_error("run advance");
        for(unsigned i=0;i<count;++i){const auto off=32+cuts*4+i*16;out->glyphs.push_back({u32(off),u32(off+4),f32(off+8),f32(off+12)});}
        e->DeleteLocalRef(packet);++wordCount;return out;
    },made);
}
struct ShieldRecipe { int background,font;float height;std::uint32_t fill,halo;float x,baseline;int caption; };
static_assert(sizeof(ShieldRecipe)==32,"shield platform recipe");
Cache<ShieldRecipe> shieldRecipes;
std::shared_ptr<const ShieldRecipe> shieldRecipe(JNIEnv* e,const std::string& payload){
    bool made=false;
    return shieldRecipes.get(payload,[&]()->std::shared_ptr<const ShieldRecipe>{
        auto input=managed(e,payload);auto packet=e->CallStaticObjectMethod(platform,shieldMethod,input);
        e->DeleteLocalRef(input);checked(e,"shield source recipe");if(!packet)return {};
        auto* data=e->GetDirectBufferAddress(packet);
        if(!data||e->GetDirectBufferCapacity(packet)!=32)throw std::runtime_error("shield recipe packet");
        auto result=std::make_shared<ShieldRecipe>();std::memcpy(result.get(),data,32);e->DeleteLocalRef(packet);
        if(!std::isfinite(result->height)||!std::isfinite(result->x)||!std::isfinite(result->baseline))throw std::runtime_error("shield recipe values");
        return result;
    },made);
}
// Item 9 (owner 2026-12-21 "icons decoded in Kotlin"): phone builds 56/58 spent 6.4 s of tile-worker time on 154 Kotlin
// BitmapRegionDecoder crops (max 321 ms), because a PNG region decode reads the sheet from its top every time. Here a sheet
// (POI icons 2048x1772, shield pages) is decoded ONCE with the NDK AImageDecoder (as satellite.cpp), unpremultiplied RGBA,
// every later icon is a row copy. Sheets stay decoded until onTrimMemory (trimTextCaches): the first version freed a sheet
// idle for 3 s, and emulator run 50802634601 then re-decoded the POI sheet 10 times (15 decodes, 3.5 s); POI sheet = 14.5 MB.
// Invocation: word() artwork misses on tile workers; trimTextCaches. Contract: crop bytes = straight RGBA like getPixels gave.
struct ArtworkSheet { int width=0,height=0;std::vector<std::uint8_t> rgba;std::chrono::steady_clock::time_point used; };
std::mutex sheetMutex;std::map<std::string,ArtworkSheet> sheets;
std::size_t releaseIdleSheets(bool all){   // sheetMutex held
    std::size_t freed=0;const auto now=std::chrono::steady_clock::now();
    for(auto& [file,sheet]:sheets)if(!sheet.rgba.empty()&&(all||now-sheet.used>std::chrono::seconds(3))){
        diag::log("artwork sheet released file=%s MB=%.2f",file.c_str(),sheet.rgba.size()/1048576.0);std::vector<std::uint8_t>().swap(sheet.rgba);++freed;}
    return freed;
}
std::vector<std::uint8_t> cropArtwork(const std::string& file,int x,int y,int w,int h){
    std::unique_lock<std::mutex> lock(sheetMutex);
    auto& sheet=sheets[file];
    if(sheet.rgba.empty()){const auto start=std::chrono::steady_clock::now();
        if(!artworkAssets)throw std::runtime_error("artwork assets unavailable");
        AAsset* asset=AAssetManager_open(artworkAssets,file.c_str(),AASSET_MODE_BUFFER);if(!asset)throw std::runtime_error("artwork sheet missing "+file);
        struct Close { AAsset* a;~Close(){AAsset_close(a);} } close{asset};
        AImageDecoder* dec=nullptr;
        if(AImageDecoder_createFromAAsset(asset,&dec)!=ANDROID_IMAGE_DECODER_SUCCESS||!dec)throw std::runtime_error("artwork sheet decoder "+file);
        struct Del { AImageDecoder* d;~Del(){AImageDecoder_delete(d);} } del{dec};
        if(AImageDecoder_setAndroidBitmapFormat(dec,ANDROID_BITMAP_FORMAT_RGBA_8888)!=ANDROID_IMAGE_DECODER_SUCCESS||
           AImageDecoder_setUnpremultipliedRequired(dec,true)!=ANDROID_IMAGE_DECODER_SUCCESS)throw std::runtime_error("artwork sheet format "+file);
        const auto* info=AImageDecoder_getHeaderInfo(dec);
        const int sw=AImageDecoderHeaderInfo_getWidth(info),sh=AImageDecoderHeaderInfo_getHeight(info);
        if(sw<=0||sh<=0||sw>4096||sh>4096)throw std::runtime_error("artwork sheet size "+file);
        const std::size_t stride=AImageDecoder_getMinimumStride(dec);std::vector<std::uint8_t> raw(stride*std::size_t(sh));
        if(AImageDecoder_decodeImage(dec,raw.data(),stride,raw.size())!=ANDROID_IMAGE_DECODER_SUCCESS)throw std::runtime_error("artwork sheet decode "+file);
        if(stride!=std::size_t(sw)*4){std::vector<std::uint8_t> packed(std::size_t(sw)*sh*4);
            for(int row=0;row<sh;++row)std::memcpy(packed.data()+std::size_t(row)*sw*4,raw.data()+std::size_t(row)*stride,std::size_t(sw)*4);raw.swap(packed);}
        sheet.width=sw;sheet.height=sh;sheet.rgba.swap(raw);
        diag::log("artwork sheet decoded file=%s %dx%d ms=%.1f",file.c_str(),sw,sh,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
    }
    if(x<0||y<0||w<=0||h<=0||x+w>sheet.width||y+h>sheet.height)throw std::runtime_error("artwork crop outside sheet "+file);
    std::vector<std::uint8_t> out(std::size_t(w)*h*4);
    for(int row=0;row<h;++row)std::memcpy(out.data()+std::size_t(row)*w*4,sheet.rgba.data()+(std::size_t(y+row)*sheet.width+x)*4,std::size_t(w)*4);
    sheet.used=std::chrono::steady_clock::now();
    return out;
}
std::uint32_t bits(float f){std::uint32_t v;std::memcpy(&v,&f,4);return v;}
// Case and optical point bucket belong to the run key; only its worker producer enters Kotlin.
std::shared_ptr<const Word> word(JNIEnv* e,int font,float stretch,const std::string& text,int kind,bool& made,bool uppercase,int pointBucket,int wrap,float expansion,float lineFactor,
                                 const PreparedLabel* previous, std::size_t& reused){
    std::string key=std::to_string(kind)+":"+std::to_string(font)+":"+std::to_string(bits(stretch))+":"+std::to_string(pointBucket)+":w"+std::to_string(wrap)+":"+(uppercase?"upper:":"source:")+text;
    if(expansion!=0||lineFactor!=0)key+=":x"+std::to_string(bits(expansion))+":l"+std::to_string(bits(lineFactor));
    // Neighbouring zoom rows can share optical variants. Reuse an immutable run only
    // on an exact cache-key match. Artwork and misses keep their existing paths.
    // Check priorRunHits and glyph positions on the same zoom in both directions.
    if (kind == 0 && previous) {
        for (const auto& variant : previous->variants) {
            if (variant.word && variant.word->key == key) {
                made = false;
                ++reused;
                return variant.word;
            }
        }
    }
    if(kind==0)return shapeRun(e,key,font,stretch,text,uppercase,pointBucket,wrap,made,expansion,lineFactor);
    return artworkImages.get(key,[&]()->std::shared_ptr<const Word>{
        // Item 9: Kotlin only names the sheet rectangle and metrics ("file x y w h advance left top"); pixels come from
        // cropArtwork (one native decode per sheet) instead of a Kotlin region decode per icon.
        auto source=static_cast<jstring>(e->CallStaticObjectMethod(platform,artworkMethod,font,kind));checked(e,"artwork source");
        if(!source){diag::log("text word skipped kind=%d bytes=%zu",kind,text.size());return {};}
        const char* chars=e->GetStringUTFChars(source,nullptr);std::string line=chars?chars:"";if(chars)e->ReleaseStringUTFChars(source,chars);e->DeleteLocalRef(source);
        std::istringstream in(line);std::string file;int x=0,y=0,w=0,h=0;float advance=0,left=0,top=0;
        if(!(in>>file>>x>>y>>w>>h>>advance>>left>>top)||w<1||w>1022||h<1||h>1022||!std::isfinite(advance)||advance<=0||!std::isfinite(left)||!std::isfinite(top))
            throw std::runtime_error("artwork source line "+line);
        auto out=std::make_shared<Word>();out->key=key;out->width=w;out->height=h;out->channels=4;
        out->advance=advance;out->left=left;out->top=top;out->cuts={0.f,advance};
        float raster=0;if(in>>raster&&raster>0)out->raster=raster;   // left out = 2
        out->pixels=cropArtwork(file,x,y,w,h);
        ++artworkCount;retainedBytes+=out->pixels.size();return out;
    },made);
}
// Signs of the transit systems: Apple's own pictures (3 pixels per point, white edge drawn in), all systems on 1024-wide sheets grouped by region.
// Table transit-signs.bin: "TSG1", count, then per picture system, size, sheet, x, y, w, h, visible w, visible h; sorted by system, size.
// Made on the build box: projects/iosmaps-core/tools-notes/transit/signs.
struct SignRow { std::uint16_t system;std::uint8_t size,sheet;std::uint16_t x,y;std::uint8_t w,h,shownW,shownH; };
static_assert(sizeof(SignRow)==12,"transit sign table row");
std::shared_ptr<const Word> signWord(std::uint32_t system,int size){
    static const std::vector<SignRow> table=[]{std::vector<SignRow> out;
        AAsset* asset=artworkAssets?AAssetManager_open(artworkAssets,"transit-signs/transit-signs.bin",AASSET_MODE_BUFFER):nullptr;
        if(!asset){diag::log("ERROR transit signs table missing");return out;}
        const auto bytes=std::size_t(AAsset_getLength(asset));const auto* data=static_cast<const std::uint8_t*>(AAsset_getBuffer(asset));
        std::uint32_t count=0;if(data&&bytes>=8)std::memcpy(&count,data+4,4);
        if(data&&bytes>=8&&!std::memcmp(data,"TSG1",4)&&bytes==8+count*sizeof(SignRow)){out.resize(count);std::memcpy(out.data(),data+8,bytes-8);}
        else diag::log("ERROR transit signs table bytes=%zu",bytes);
        AAsset_close(asset);diag::log("transit signs table pictures=%zu",out.size());return out;}();
    const auto at=std::lower_bound(table.begin(),table.end(),std::pair(system,size),[](const SignRow& r,const auto& k){return std::pair(std::uint32_t(r.system),int(r.size))<k;});
    if(at==table.end()||at->system!=system||at->size!=size)return {};
    bool made=false;const auto key="sign:"+std::to_string(system)+":"+std::to_string(size);
    auto word=artworkImages.get(key,[&]()->std::shared_ptr<const Word>{
        auto out=std::make_shared<Word>();out->key=key;out->channels=4;out->raster=3;out->width=at->w;out->height=at->h;
        out->advance=at->shownW*2/3.f;out->lineHeight=at->shownH*2/3.f;
        out->pixels=cropArtwork("transit-signs/transit-signs-"+std::to_string(at->sheet)+".webp",at->x,at->y,at->w,at->h);
        ++artworkCount;retainedBytes+=out->pixels.size();return out;},made);
    if(made){   // a decoded sheet is 4 MB: only the last three regions stay decoded
        std::lock_guard<std::mutex> lock(sheetMutex);
        for(;;){ArtworkSheet* oldest=nullptr;int decoded=0;
            for(auto& [file,sheet]:sheets)if(file.rfind("transit-signs/",0)==0&&!sheet.rgba.empty()){++decoded;if(!oldest||sheet.used<oldest->used)oldest=&sheet;}
            if(decoded<=3)break;
            std::vector<std::uint8_t>().swap(oldest->rgba);}
    }
    return word;
}
// townDot — small black-and-white dot (solid) or ring on a town. town-dots.webp: cells of 30 pixels, 3 per point, picture in the middle: rings of
// icon size 2..8, then solid dots of size 1..4. Cut from Apple's Default_Icons @3x (SettlementDot-Ring-City 101523, SettlementDot-Solid-City 101524;
// the CapitalCity pictures are the same ones) by tools-notes/match/dotsheet.py. Size = 4 + the step of PID189, as for the traffic icons.
// grey: the dot while a place is open. Its black part measured on an iPhone picture, (165,164,160).
std::shared_ptr<const Word> townDot(const std::string& name,std::uint32_t step,bool grey=false){
    const bool ring=name.rfind("SettlementDot-Ring",0)==0;if(!ring&&name.rfind("SettlementDot-Solid",0)!=0)return {};
    constexpr int kSteps[]={-1,2,-2,3,-3,4,5,1,-4},kRing[]={12,15,18,21,24,27,30},kSolid[]={9,12,14,14};
    const int wanted=4+(step>=1&&step<=9?kSteps[step-1]:0),size=ring?std::clamp(wanted,2,8):std::clamp(wanted,1,4);
    const int cell=ring?size-2:6+size,pixels=ring?kRing[size-2]:kSolid[size-1];
    bool made=false;const auto key=(grey?"town-grey:":"town:")+std::to_string(cell);
    return artworkImages.get(key,[&]()->std::shared_ptr<const Word>{
        auto out=std::make_shared<Word>();out->key=key;out->channels=4;out->raster=3;out->width=out->height=pixels;
        out->advance=out->lineHeight=pixels*2/3.f;
        out->pixels=cropArtwork("town-dots.webp",cell*30+(30-pixels)/2,(30-pixels)/2,pixels,pixels);
        constexpr int kGrey[]={165,164,160};
        if(grey)for(std::size_t i=0;i+3<out->pixels.size();i+=4)for(int c=0;c<3;++c)out->pixels[i+c]=std::uint8_t(kGrey[c]+(255-kGrey[c])*out->pixels[i+c]/255);
        ++artworkCount;retainedBytes+=out->pixels.size();return out;},made);
}
// oneWayArrow — thin grey arrow with a pale edge, pointing right, on a one way street. one-way-arrow.webp = Apple's roadArrow_standard (icon 3370 of
// Default_Icons @3x), made half as large: it is shown at 12 to 15 points.
std::shared_ptr<const Word> oneWayArrow(){
    bool made=false;
    return artworkImages.get("one-way-arrow",[&]()->std::shared_ptr<const Word>{
        auto out=std::make_shared<Word>();out->key="one-way-arrow";out->channels=4;out->raster=3;out->width=out->height=48;out->advance=out->lineHeight=32;
        out->pixels=cropArtwork("one-way-arrow.webp",0,0,48,48);++artworkCount;retainedBytes+=out->pixels.size();return out;},made);
}
// A badge under a station name, from its picture (premultiplied) to artwork (straight).
std::shared_ptr<const Word> rowWord(const StationSign::Badge& badge,float density){
    bool made=false;
    return artworkImages.get(badge.key,[&]()->std::shared_ptr<const Word>{
        const auto& p=*badge.picture;if(p.w<1||p.h<1||p.w>1022||p.h>1022)return {};
        auto out=std::make_shared<Word>();out->key=badge.key;out->channels=4;out->raster=density;out->width=p.w;out->height=p.h;
        out->advance=float(p.w)*2/density;out->lineHeight=float(p.h)*2/density;out->pixels=p.rgba;
        for(std::size_t i=0;i+3<out->pixels.size();i+=4)if(const unsigned a=out->pixels[i+3];a&&a<255)
            for(int c=0;c<3;++c)out->pixels[i+c]=std::uint8_t(std::min(255u,(out->pixels[i+c]*255u+a/2)/a));
        ++artworkCount;retainedBytes+=out->pixels.size();return out;},made);
}
std::shared_ptr<const TextLooks> looks(JNIEnv* e,const style::Sheet& sheet,int styleIndex,const style::Attrs& attrs,unsigned type,unsigned rank,unsigned kind){
    std::string key=std::to_string(styleIndex)+":"+std::to_string(type)+":"+std::to_string(rank)+":"+std::to_string(kind);
    for(auto [k,v]:attrs)key+=":"+std::to_string(k)+"="+std::to_string(v);
    bool made=false;
    return appearances.get(key,[&](){
        std::vector<jint> packed;packed.reserve(attrs.size()*2);for(auto [k,v]:attrs){packed.push_back(jint(k));packed.push_back(jint(v));}
        auto a=e->NewIntArray(jsize(packed.size()));if(!a)throw std::runtime_error("text attrs allocation");
        e->SetIntArrayRegion(a,0,jsize(packed.size()),packed.data());
        auto packet=e->CallStaticObjectMethod(platform,appearanceMethod,styleIndex,a,int(type),int(rank),int(kind));e->DeleteLocalRef(a);checked(e,"appearance resolution");
        const auto* data=static_cast<const std::uint8_t*>(e->GetDirectBufferAddress(packet));
        if(!data||e->GetDirectBufferCapacity(packet)!=480)throw std::runtime_error("appearance packet");
        auto out=std::make_shared<TextLooks>();
        // VectorKit PointLabelFeature::textColor: POI captions whose source (PID213) is 5/6 take the icon's ink.
        std::array<std::uint32_t,2> iconInk{};
        if(placeNames(std::uint8_t(kind))){auto ink=static_cast<jintArray>(e->CallStaticObjectMethod(platform,iconColourMethod,int(type)));checked(e,"icon text colours");
            if(!ink||e->GetArrayLength(ink)!=2)throw std::runtime_error("icon text colour packet");
            jint v[2];e->GetIntArrayRegion(ink,0,2,v);e->DeleteLocalRef(ink);checked(e,"icon text colour values");
            iconInk={std::uint32_t(v[0]),std::uint32_t(v[1])};}
        for(unsigned z=0;z<24;++z){auto& row=(*out)[z];const auto* p=data+20*z;
            std::memcpy(&row.font,p,4);std::memcpy(&row.stretch,p+4,4);std::memcpy(&row.height,p+8,4);
            std::memcpy(&row.fill,p+12,4);std::memcpy(&row.halo,p+16,4);
            if(!std::isfinite(row.stretch)||row.stretch<=0||!std::isfinite(row.height))throw std::runtime_error("appearance values");
            // LabelTextStyleGroup::update reads PID109 into its scaled halo field+0x68. The SDF
            // remains shared; only the threshold uses this source radius in points, not another raster.
            float radius=1.5f;const auto values=sheet.resolve(styleIndex,attrs,int(z));
            values.number(109,radius);if(!std::isfinite(radius)||radius<0)throw std::runtime_error("source halo radius");
            const auto source=values.has(213)?values.integer(213):0u;
            if((source==5||source==6)&&iconInk[source-5]){float shift=0;values.number(482,shift);
                if(!std::isfinite(shift))throw std::runtime_error("label colour shift");
                row.fill=iosIconTextColour(iconInk[source-5],shift);++iconInkRows;}
            out->haloWidth[z]=radius;
            values.number(122,out->repeat[z]);
            {auto& m=out->margin[z];float all=-1;values.number(152,all);m={all,all,all,all,-1,-1};
                constexpr unsigned pids[]={156,154,153,155,230,231};for(int k=0;k<6;++k)values.number(pids[k],m[k]);
                for(auto& v:m)if(v>=0)v=std::min(v,64.f);}
            if(values.colour(147,out->shadow[z])&&(out->shadow[z]>>24)&&values.has(307)){
                float at[2]={0,0};for(const auto& [pid,bytes]:values.raw)if(pid==146&&bytes.size()==8)std::memcpy(at,bytes.data(),8);
                const float blur=float(values.integer(307))/4;   // fixedPoint6_2Decoder in VectorKit's table of settings (0x1e5e54da8)
                if(std::isfinite(at[0])&&std::isfinite(at[1]))out->shadowAt[z]={std::clamp(at[0],-32.f,32.f),std::clamp(at[1],-32.f,32.f),blur};}
            float room=0;values.number(193,room);out->room[z]=std::isfinite(room)?std::clamp(room,0.f,64.f):0.f;
            // Unmatched place points keep the previous type rule (2/187); every matched style decides by PID111.
            out->uppercase[z]=styleIndex>=0?values.integer(111)!=0:(type==2||type==187);
            // HorizontalTextLabelPart::updateWithStyle 0x1b67c8698 <- LabelPointStyleGroup+0xc <- PID112 (0x70);
            // 1 selects the part's default 18 glyphs (0x12), 0 disables wrapping. Point captions only (curved road text never wraps).
            if(type!=0&&styleIndex>=0&&values.has(112)){const auto limit=values.integer(112);out->wrapGlyphs[z]=std::uint8_t(limit==1?18:std::min(limit,255u));}
            // Item 8c: PID119 Font Expansion (float points, also street names: FontSizeInfo::update 0x1b6900f0c reads it for every
            // label) and PID402 line height (integer hundredths, point captions only).
            if(styleIndex>=0){float expansion=0;values.number(119,expansion);
                if(!std::isfinite(expansion)||expansion<0||expansion>64)throw std::runtime_error("label font expansion");
                out->expansion[z]=expansion;
                if(type!=0&&values.has(402)){const auto hundredths=values.integer(402);if(hundredths>0&&hundredths<1000)out->lineFactor[z]=float(hundredths)*.01f;}}
        }
        e->DeleteLocalRef(packet);++lookCount;return out;
    },made);
}
}
// Purpose: bind the app ClassLoader on its Java caller without loading assets on the UI thread.
// Invocation: NativeCore.start's synchronous binding callback. Contract: retain only VM/class/AssetManager;
// initializeTextWorker performs the expensive boot before the existing load worker publishes any service/jobs.
void initTextBridge(JNIEnv* e,jobject assets){
    if(platform)return;
    e->GetJavaVM(&vm);auto local=e->FindClass("com/iosmaps/core/MapTextPlatform");checked(e,"MapTextPlatform class");
    platform=static_cast<jclass>(e->NewGlobalRef(local));e->DeleteLocalRef(local);
    bootMethod=e->GetStaticMethodID(platform,"boot","(Landroid/content/res/AssetManager;)I");
    appearanceMethod=e->GetStaticMethodID(platform,"appearance","(I[IIII)Ljava/nio/ByteBuffer;");
    rasterMethod=e->GetStaticMethodID(platform,"raster","(IFLjava/lang/String;IZ)Ljava/nio/ByteBuffer;");checked(e,"text method signatures");
    shapeMethod=e->GetStaticMethodID(platform,"shape","(IFLjava/lang/String;ZIIFF)Ljava/nio/ByteBuffer;");
    glyphMethod=e->GetStaticMethodID(platform,"rasterGlyph","(IIIFII)Lcom/iosmaps/core/GlyphBitmap;");
    auto bitmapClass=e->FindClass("com/iosmaps/core/GlyphBitmap");checked(e,"glyph bitmap class");
    bitmapLow=e->GetFieldID(bitmapClass,"low","Landroid/graphics/Bitmap;");bitmapHigh=e->GetFieldID(bitmapClass,"high","Landroid/graphics/Bitmap;");
    bitmapMetrics=e->GetFieldID(bitmapClass,"metrics","[F");bitmapClose=e->GetMethodID(bitmapClass,"close","()V");
    e->DeleteLocalRef(bitmapClass);checked(e,"glyph bridge signatures");
    shieldMethod=e->GetStaticMethodID(platform,"shieldStyle","(Ljava/lang/String;)Ljava/nio/ByteBuffer;");checked(e,"shield recipe signature");
    badgeMethod=e->GetStaticMethodID(platform,"transitBadge","(Ljava/lang/String;IF)Ljava/nio/ByteBuffer;");checked(e,"transit badge signature");
    iconColourMethod=e->GetStaticMethodID(platform,"iconTextColours","(I)[I");checked(e,"icon text colour signature");
    textAssets=e->NewGlobalRef(assets);checked(e,"text assets reference");
    artworkMethod=e->GetStaticMethodID(platform,"artworkSource","(II)Ljava/lang/String;");checked(e,"artwork source signature");
    artworkAssets=AAssetManager_fromJava(e,textAssets);   // textAssets is a global reference: lives for the process
}
void initializeTextWorker(){
    auto* e=workerEnv();
    sourceStyleCount=e->CallStaticIntMethod(platform,bootMethod,textAssets);checked(e,"text assets initialization");
    diag::log("text engine ready styles=%d textFormat=RG8 artworkFormat=RGBA8",sourceStyleCount);
}
std::shared_ptr<const Picture> badgePicture(std::uint32_t type,const std::string& text,std::uint32_t argb,float density){
    static std::mutex guard;static std::map<std::string,std::weak_ptr<const Picture>> known;   // gone when no tile or picture sheet uses it
    const std::string payload=std::to_string(type)+"\n"+text,key=std::to_string(argb)+":"+std::to_string(density)+":"+payload;
    {std::lock_guard<std::mutex> l(guard);if(auto p=known[key].lock())return p;}
    auto* e=workerEnv();
    auto input=managed(e,payload);auto packet=e->CallStaticObjectMethod(platform,badgeMethod,input,jint(argb),jfloat(density));
    e->DeleteLocalRef(input);checked(e,"transit badge");if(!packet)return {};
    const auto* data=static_cast<const std::uint8_t*>(e->GetDirectBufferAddress(packet));const auto bytes=e->GetDirectBufferCapacity(packet);
    auto out=std::make_shared<Picture>();
    if(data&&bytes>8){std::int32_t size[2];std::memcpy(size,data,8);out->w=size[0];out->h=size[1];}
    if(out->w<=0||out->h<=0||out->w>1024||out->h>1024||bytes!=8+jlong(out->w)*out->h*4)throw std::runtime_error("transit badge packet");
    out->rgba.assign(data+8,data+bytes);e->DeleteLocalRef(packet);
    std::lock_guard<std::mutex> l(guard);known[key]=out;return out;
}
// traffic-incidents.webp: 4 columns (crash, roadwork, warning, no entry) x 4 rows (icon sizes 3, 4, 6, 7), cells of 114 pixels, 3 pixels per
// point, icon in the middle. Composed from Apple's Default_Icons @3x (map key 65544, art style 10) by tools-notes/incidents/incicon.py.
std::shared_ptr<const Picture> incidentPicture(std::uint32_t kind,int size,float density,float& points){
    constexpr int kCell=114,kColumns[]={-1,0,1,3,2,2,2,3};constexpr float kPoints[]={16,18,22,26};
    const int column=kind<8?kColumns[kind]:-1,row=size<=3?0:size<=5?1:size==6?2:3;
    points=kPoints[row];if(column<0||!(density>0))return {};
    static std::mutex guard;static std::map<std::array<int,3>,std::shared_ptr<const Picture>> known;
    const std::array<int,3> key{column,row,int(std::lround(density*100))};
    std::lock_guard<std::mutex> l(guard);auto& kept=known[key];if(kept)return kept;
    const auto art=cropArtwork("traffic-incidents.webp",column*kCell,row*kCell,kCell,kCell);
    auto out=std::make_shared<Picture>();out->w=out->h=std::clamp(int(std::lround(kCell/3.f*density)),1,1024);out->rgba.resize(std::size_t(out->w)*out->h*4);
    const auto at=[&](int x,int y,int c){x=std::clamp(x,0,kCell-1);y=std::clamp(y,0,kCell-1);const auto* p=&art[(std::size_t(y)*kCell+x)*4];return c==3?float(p[3]):float(p[c])*p[3]/255;};
    const float step=float(kCell)/float(out->w);
    for(int y=0;y<out->h;++y)for(int x=0;x<out->w;++x){const float u=(x+.5f)*step-.5f,v=(y+.5f)*step-.5f;const int i=int(std::floor(u)),j=int(std::floor(v));const float a=u-i,b=v-j;
        for(int c=0;c<4;++c)out->rgba[(std::size_t(y)*out->w+x)*4+c]=std::uint8_t(std::lround((at(i,j,c)*(1-a)+at(i+1,j,c)*a)*(1-b)+(at(i,j+1,c)*(1-a)+at(i+1,j+1,c)*a)*b));}
    kept=out;return out;
}
int glyphPadding(){return rasterPadding;}
void configureGlyphRaster(int padding){
    if(padding<1||padding>32)throw std::runtime_error("glyph padding configuration");rasterPadding=padding;
    diag::log("glyph renderer supersample=4 padding=%d format=RG8 coverage=degamma sdfMidpoint=127.5",padding);
}
std::size_t glyphRasterCount(){return rasterCount.load();}
std::string glyphKey(const Word& run,const PositionedGlyph& glyph,int bucket){
    return "glyph:"+std::to_string(glyph.font)+":"+std::to_string(glyph.id)+":"+
        std::to_string(bucket)+":"+std::to_string(bits(run.stretch));
}
namespace {
// Purpose: lock platform bitmap storage in place, including its actual row stride.
// Invocation: raster worker. Contract: every successful lock is released before Java recycles; native image is
// written once, not copied through ByteBuffers. Verification: Actions A8/colour/stride and SDF assertions.
struct BitmapLock {
    JNIEnv* env; jobject bitmap;AndroidBitmapInfo info{};void* data=nullptr;
    BitmapLock(JNIEnv* e,jobject b):env(e),bitmap(b){
        if(!b||AndroidBitmap_getInfo(e,b,&info)!=ANDROID_BITMAP_RESULT_SUCCESS||
           AndroidBitmap_lockPixels(e,b,&data)!=ANDROID_BITMAP_RESULT_SUCCESS)throw std::runtime_error("glyph bitmap lock");
    }
    ~BitmapLock(){if(data)AndroidBitmap_unlockPixels(env,bitmap);}
};
void rasterGlyph(JNIEnv* e,float stretch,PositionedGlyph glyph,int bucket,Word& image,SdfScratch& sdf){
    if(rasterPadding==0)throw std::runtime_error("glyph renderer not configured");
    const int ss=4; // VectorKit24B156 LabelManagerC2,0x1b68a8204 stores4 at renderer+0x68.
    auto packet=e->CallStaticObjectMethod(platform,glyphMethod,int(glyph.font),int(glyph.id),bucket,stretch,ss,rasterPadding);
    checked(e,"platform glyph raster");if(!packet)throw std::runtime_error("missing glyph bitmap");
    struct Close { JNIEnv* e;jobject value;~Close(){e->CallVoidMethod(value,bitmapClose);if(e->ExceptionCheck()){e->ExceptionDescribe();e->ExceptionClear();}} } close{e,packet};
    auto low=e->GetObjectField(packet,bitmapLow);auto high=e->GetObjectField(packet,bitmapHigh);
    auto metrics=static_cast<jfloatArray>(e->GetObjectField(packet,bitmapMetrics));checked(e,"glyph bitmap fields");
    if(!metrics||e->GetArrayLength(metrics)!=6)throw std::runtime_error("glyph metrics length");
    float m[6];e->GetFloatArrayRegion(metrics,0,6,m);checked(e,"glyph metrics");
    for(float v:m)if(!std::isfinite(v))throw std::runtime_error("glyph metric value");
    BitmapLock coverage(e,low);image.width=int(coverage.info.width);image.height=int(coverage.info.height);
    image.advance=m[0];image.left=m[1];image.top=m[2];
    if(image.width<1||image.height<1||image.width>1022||image.height>512||m[3]!=bucket||m[4]!=rasterPadding||m[5]!=ss)
        throw std::runtime_error("glyph raster bounds");
    if(coverage.info.format==ANDROID_BITMAP_FORMAT_RGBA_8888){
        if(high)throw std::runtime_error("colour glyph has SDF mask");image.channels=4;image.pixels.resize(std::size_t(image.width)*image.height*4);
        for(int y=0;y<image.height;++y)for(int x=0;x<image.width;++x){
            const auto* src=static_cast<const std::uint8_t*>(coverage.data)+y*coverage.info.stride+x*4;auto* dst=image.pixels.data()+(std::size_t(y)*image.width+x)*4;
            dst[3]=src[3];for(int c=0;c<3;++c)dst[c]=src[3]?std::uint8_t(std::min(255u,(static_cast<unsigned>(src[c])*255+src[3]/2)/src[3])):0;
        }
    }else{
        if(coverage.info.format!=ANDROID_BITMAP_FORMAT_A_8)throw std::runtime_error("glyph coverage format");
        BitmapLock supersampled(e,high);
        if(supersampled.info.format!=ANDROID_BITMAP_FORMAT_A_8||supersampled.info.width!=coverage.info.width*ss||supersampled.info.height!=coverage.info.height*ss)
            throw std::runtime_error("glyph supersample dimensions");
        // Same initializer exponent and truncation as VectorKit call_once proxy0x1b754e060.
        static const auto gamma=[](){std::array<std::uint8_t,256> table{};float exponent;const std::uint32_t raw=0x3f0e38e4;std::memcpy(&exponent,&raw,4);
            for(unsigned i=0;i<256;++i)table[i]=std::uint8_t(std::pow(float(i)*(1.f/255.f),exponent)*255.f);return table;}();
        const auto before=sdf.distance.capacity();
        image.channels=2;image.pixels=glyphSdf(sdf,static_cast<const std::uint8_t*>(coverage.data),coverage.info.stride,
            static_cast<const std::uint8_t*>(supersampled.data),supersampled.info.stride,image.width,image.height,ss,rasterPadding,gamma);
        if(sdf.distance.capacity()>before)diag::log("glyph sdf scratch grew px=%zu",sdf.distance.capacity()); // grow-only, rare
    }
    ++rasterCount;
}
// Purpose: event-driven raster work outside tile/UI/render threads. Invocation: frame glyph-cache miss.
// Contract: one worker, at most256 queued jobs; the frame cache coalesces keys. Completion publishes before
// waking the existing core condition variable. Evicted queued cells cannot reinsert themselves into the cache.
// Verification: Actions cache-bound/raster counters and still-frame tour, existing bounded upload diagnostics.
struct GlyphWorker {
    struct Job { std::shared_ptr<GlyphCell> cell;float stretch;PositionedGlyph glyph;int bucket; };
    std::mutex mutex;std::condition_variable wake;std::deque<Job> jobs;
    SdfScratch sdf; // reused by every glyph on this one thread, as VectorKit keeps its SDF buffers on the renderer
    GlyphWorker(){std::thread([this]{
        // Name the raster worker before ART attachment so threads cpu reports it separately.
        if (pthread_setname_np(pthread_self(), "core-glyph") != 0) diag::log("glyph thread naming failed");
        auto* e=workerEnv();
        for(;;){Job job;{std::unique_lock<std::mutex> guard(mutex);wake.wait(guard,[&]{return !jobs.empty();});job=std::move(jobs.front());jobs.pop_front();}
            if(e->PushLocalFrame(16)!=JNI_OK){if(e->ExceptionCheck())e->ExceptionClear();job.cell->state.store(2,std::memory_order_release);textRasterReady();continue;}
            try{rasterGlyph(e,job.stretch,job.glyph,job.bucket,job.cell->image,sdf);job.cell->state.store(1,std::memory_order_release);}
            catch(const std::exception& failure){if(e->ExceptionCheck()){e->ExceptionDescribe();e->ExceptionClear();}
                diag::log("glyph raster failed bucket=%d reason=%s",job.bucket,failure.what());job.cell->state.store(2,std::memory_order_release);}
            e->PopLocalFrame(nullptr);textRasterReady();
        }}).detach();}
};
}
std::shared_ptr<GlyphCell> requestGlyph(const Word& run,PositionedGlyph glyph,int bucket){
    static auto* worker=new GlyphWorker; // process-owned; no Activity/Surface lifetime or destructor race
    std::lock_guard<std::mutex> guard(worker->mutex);if(worker->jobs.size()>=256)return {};
    auto cell=std::make_shared<GlyphCell>();cell->image.key=glyphKey(run,glyph,bucket);
    worker->jobs.push_back({cell,run.stretch,glyph,bucket});worker->wake.notify_one();return cell;
}
// Purpose: prepare source-visible font variants without holding back required ground/road geometry.
// Invocation: core's label-role worker after geometry upload, including disk restores. Contract: source
// digest/count gate, immutable input/shared appearances/words, immutable returned payload. The render
// thread alone publishes the result; geometry/cache bytes stay unchanged. No GPU or UI-thread work.
// Verification: actual upload-before-text trace gate, platform contracts and real UI tour.
std::shared_ptr<const LabelData> prepareLabels(const MeshStyle& mesh,const std::array<std::uint8_t,20>& digest,const std::string& tileId,
                                             int zoom,std::shared_ptr<const LabelData> previous,int look,float density){
    static constexpr std::array<std::uint8_t,20> expected={0x6c,0xa4,0x2c,0x4a,0xf1,0xf1,0xc5,0x2e,0xa3,0xcf,0xb4,0x9c,0xa5,0xfe,0xb8,0x6c,0x47,0xf8,0xb6,0xd4};
    if(mesh.labels.empty())return {};
    if(digest!=expected||!mesh.sheet||mesh.sheet->styleCount()!=std::size_t(sourceStyleCount))throw std::runtime_error("label stylesheet identity/count");
    auto* e=workerEnv();auto ready=std::make_shared<LabelData>();ready->labels.resize(mesh.labels.size());ready->tileId=tileId;ready->look=look;
    if(zoom<0||zoom>23)throw std::runtime_error("label demand zoom");
    // Memory list item 3 (owner 2026-12-14): keep shaped text for the CURRENT zoom row only. Before, every visited row's
    // variants were carried forward (prepareLabels held 20.4 MB in heapprofd r49289087627). The previous payload stays on
    // the tile until this one replaces it, and its words stay in the shared run cache while it lives, so re-shaping a
    // row that is still in view is a cache hit; returning to a row that was dropped shapes it again.
    if(previous&&previous->labels.size()!=mesh.labels.size())throw std::runtime_error("label snapshot count");
    ready->preparedZooms=std::uint32_t{1}<<zoom;
    if(e->PushLocalFrame(64)!=JNI_OK){checked(e,"tile text local frame");throw std::runtime_error("tile text local frame");}
    struct Locals { JNIEnv* env;~Locals(){env->PopLocalFrame(nullptr);} } locals{e};
    std::set<const Word*> distinct;std::size_t shaped=0,bytes=0,styleMisses=0,reused=0;
    for(std::size_t i=0;i<mesh.labels.size();++i){const auto& source=mesh.labels[i];auto& dest=ready->labels[i];
        if(source.attrs>=mesh.attrs.size())throw std::runtime_error("label attrs range");
        // Transit: the feature's style with that look's attributes; a label that has a style only outside Transit is not shown.
        const bool own=look==kLookBrowse||mesh.kind==8;
        const bool trail=own&&mesh.kind!=8&&isTrail(mesh.attrs[source.attrs]);   // its name is grey with it (mesh.hpp trailStyle)
        const auto changed=trail?trailStyle(*mesh.sheet,source.style,mesh.attrs[source.attrs],false):own?std::pair<int,style::Attrs>{}:lookStyle(*mesh.sheet,source.style,mesh.attrs[source.attrs],look);
        const auto& attrs=own&&!trail?mesh.attrs[source.attrs]:changed.second;
        const int sourceStyle=own&&!trail?source.style:changed.first;
        if(sourceStyle<0&&source.style>=0){dest.minZoom=252;continue;}
        auto retain=[&](int font,float stretch,const std::string& text,int kind,bool uppercase=false,int pointBucket=12,int wrap=0,float expansion=0,float lineFactor=0){bool made=false;
            auto w=word(e,font,stretch,text,kind,made,uppercase,pointBucket,wrap,expansion,lineFactor,previous ? &previous->labels[i] : nullptr,reused);
            if(w){if(kind==0)distinct.insert(w.get());if(made){if(kind==0)++shaped;bytes+=w->pixels.size();}}return w;};
        // iOS rank knobs (see LabelRanks): the label style's text query (LabelStyle::styleQueryForComponent boundary, as looks),
        // falling back to the feature style; one resolve per zoom per distinct (style, attrs), shared across tiles.
        {const auto rankAttrs=style::Sheet::textAttributes(attrs);const int matched=mesh.sheet->match(rankAttrs);
            const int rankStyle=matched>=0?matched:sourceStyle;
            std::string rankKey=std::to_string(rankStyle);for(auto [k,v]:rankAttrs)rankKey+=":"+std::to_string(k)+"="+std::to_string(v);
            bool made=false;dest.ranks=labelRanks.get(rankKey,[&](){auto r=std::make_shared<LabelRanks>();
                for(int z=0;z<24;++z){r->priority[z]=0x7fffffffu;r->tie[z]=0;r->position[z]=9;r->allowed[z]=0x8000;if(rankStyle<0)continue;
                    const auto v=mesh.sheet->resolve(rankStyle,rankAttrs,z);const auto p=v.integer(157);r->priority[z]=p?p:0x7fffffffu;
                    float tie=0;v.number(158,tie);r->tie[z]=std::isfinite(tie)?tie:0;
                    const auto mask=v.integer(224)&0xffffu;   // 1,2,4..0x100 -> 0..8 (0x1b68fbee0 switch), else 9
                    for(std::uint8_t b=0;b<9;++b)if(mask==(1u<<b)){r->position[z]=b;break;}
                    if(v.has(225))r->allowed[z]=std::uint16_t(v.integer(225));
                    if(mesh.kind==0)for(const auto& [pid,bytes]:v.raw)if(pid==113&&bytes.size()>1){
                        const std::string icon(bytes.begin(),std::find(bytes.begin(),bytes.end(),std::uint8_t(0)));
                        r->dot[z]=townDot(icon,v.integer(189));r->greyDot[z]=townDot(icon,v.integer(189),true);float gap=1.75f;v.number(230,gap);r->dotGap[z]=std::isfinite(gap)?std::clamp(gap,0.f,16.f):1.75f;}}
                return r;},made);
            if(source.arrow){
                dest.arrows=arrowLooks.get(rankKey,[&](){auto a=std::make_shared<ArrowLook>();
                    for(int z=0;z<24&&rankStyle>=0;++z){const auto v=mesh.sheet->resolve(rankStyle,rankAttrs,z);
                        if(!v.integer(129)||(v.has(91)&&!v.integer(91)))continue;
                        float half=0,every=0;v.number(130,half);v.number(131,every);
                        if(std::isfinite(half)&&half>0&&half<=32){a->half[z]=half;a->every[z]=std::isfinite(every)?every:0;}}
                    return a;},made);
                int first=0;while(first<24&&!(dest.arrows->half[first]>0))++first;
                if(first>=24){dest.minZoom=252;continue;}
                dest.minZoom=std::max(source.minZoom,std::uint32_t(first));dest.artwork=oneWayArrow();
                if(!source.text.empty())dest.looks=looks(e,*mesh.sheet,rankStyle,rankAttrs,0,source.rank,mesh.kind);
                continue;}}
        if(source.isShield){
            const auto recipe=shieldRecipe(e,std::to_string(source.shield)+"\n"+source.text);
            if(!recipe)continue;
            dest.artwork=retain(recipe->background,1,"",2);dest.minZoom=source.minZoom;
            // Owner 2026-12-21 "highway icons wrong and too many": iOS shields are parts of the road's line label
            // (UniLineLabelFeature::newShieldPart 0x1b68ed65c), shown only at zooms where the road style's PID91 is on
            // (LabelLineStyleGroup+0x38, prepareStyleGroup<LabelLineStyleGroup> 0x1b6911148). Shields had no style range
            // at all, so every route showed from its tile min zoom (sim run 50792429493: iOS z10 = 0 shields, ours ~50).
            {std::string visibleKey="sign:"+std::to_string(sourceStyle);for(auto [k,v]:attrs)visibleKey+=":"+std::to_string(k)+"="+std::to_string(v);
                bool made=false;const auto range=roadIntervals.get(visibleKey,[&](){return std::make_shared<std::array<float,2>>(mesh.sheet->signBounds(attrs));},made);
                dest.minZoom=std::max(dest.minZoom,(*range)[0]);dest.endZoom=std::min(dest.endZoom,(*range)[1]);}
            dest.captionOffset={recipe->x,recipe->baseline};
            if(recipe->caption&&recipe->height>0&&!source.text.empty()){
                bool made=false;
                dest.looks=appearances.get("shield:"+std::to_string(recipe->background),[&](){
                    auto rows=std::make_shared<TextLooks>();rows->haloWidth.fill(1.5f);for(auto& row:*rows)row={recipe->font,1,recipe->height,recipe->fill,recipe->halo};++lookCount;return rows;
                },made);
                if(dest.variants.empty())dest.variants.push_back({recipe->font,1,retain(recipe->font,1,source.text,0)});
            }
            continue;
        }
        if(placeNames(mesh.kind)){dest.artwork=retain(int(source.type),1,"",1);}
        if(source.sign&&source.sign->size[std::size_t(zoom)]){const auto& sign=*source.sign;
            for(const auto system:sign.systems)if(auto w=signWord(system,sign.size[std::size_t(zoom)]))dest.signs.push_back(std::move(w));
            // No system with a sign: the map's own station icon (OURS; rail 24, bus 127, tram 185, metro 188).
            if(dest.signs.empty()){const auto m=sign.mode;if(auto w=retain(m/100==1?24:m/100==2||m/100==7?127:m/100==9?185:188,1,"",1))dest.signs.push_back(std::move(w));}
            for(std::size_t b=0;b<sign.row.size();++b)if(auto w=rowWord(sign.row[b],density)){dest.row.push_back(std::move(w));dest.rowOf.push_back(std::uint8_t(b));}}
        if(source.text.empty())continue;
        dest.minZoom=source.minZoom;
        if(!source.point){
            // Item 2: raised-road (DaVinci mesh road, kind 6) names skip the road style's PID91, like iOS isOnMeshRoad; without it
            // every style-66 name ended at z16 (7th Ave style 10014 [11,16)) and the 3D view drew no road names (emulator 50829762508).
            const bool onMeshRoad=mesh.kind==6;
            std::string intervalKey=std::string(onMeshRoad?"m:":"")+std::to_string(sourceStyle);for(auto [k,v]:attrs)intervalKey+=":"+std::to_string(k)+"="+std::to_string(v);
            bool made=false;const auto interval=roadIntervals.get(intervalKey,[&](){return std::make_shared<std::array<float,2>>(mesh.sheet->labelBounds(sourceStyle,attrs,onMeshRoad));},made);
            dest.minZoom=std::max(dest.minZoom,(*interval)[0]);dest.endZoom=(*interval)[1];
        }else{   // point labels: style PID91 zoom range (Sheet::visibleBounds), max with the tile's own min zoom (attr 85)
            std::string visibleKey="v:"+std::to_string(sourceStyle);for(auto [k,v]:attrs)visibleKey+=":"+std::to_string(k)+"="+std::to_string(v);
            bool made=false;const auto range=roadIntervals.get(visibleKey,[&](){return std::make_shared<std::array<float,2>>(mesh.sheet->visibleBounds(sourceStyle,attrs));},made);
            dest.minZoom=std::max(dest.minZoom,(*range)[0]);dest.endZoom=std::min(dest.endZoom,(*range)[1]);
        }
        dest.minZoom=std::max(dest.minZoom,source.fromZoom);dest.endZoom=std::min(dest.endZoom,source.toZoom);
        if(dest.minZoom>=std::min(24.f,dest.endZoom))continue;
        const auto textAttrs=style::Sheet::textAttributes(attrs);
        const int matchedText=mesh.sheet->match(textAttrs);
        dest.resolvedStyle=matchedText>=0?matchedText:sourceStyle;
        if(dest.resolvedStyle<0&&++styleMisses<=3){std::string observed;
            for(const auto& [key,value]:textAttrs)observed+=(observed.empty()?"":",")+std::to_string(key)+"="+std::to_string(value);
            diag::log("text style miss tile=%s kind=%u type=%u attrs=%s",tileId.c_str(),unsigned(mesh.kind),source.type,observed.c_str());}
        dest.looks=looks(e,*mesh.sheet,dest.resolvedStyle,textAttrs,source.point?(source.type?source.type:3):0,source.rank,mesh.kind);
        if(source.point&&mesh.kind==0){auto grey=textAttrs;bool known=false;for(auto& kv:grey)if(kv.first==65605){kv.second=0;known=true;}
            if(const int s=known?mesh.sheet->match(grey):-1;s>=0)dest.muted=looks(e,*mesh.sheet,s,grey,source.type?source.type:3,source.rank,mesh.kind);}
        // Purpose: demand optical variants by camera row, retaining already visited shapes by shared ownership.
        // Invocation: optional label worker; Contract: no render-thread shaping or speculative future rows.
        // Verification: preparedZooms admission plus existing source appearance/optical contracts.
        for(int z=zoom;z<=zoom;++z){const auto& row=(*dest.looks)[z];
            if(z<dest.minZoom||z>=dest.endZoom||row.height<=0||!(row.fill>>24))continue;
            // Prepare only integer neighbours reachable between this source look and its next zoom row.
            // VectorKit FontTrackingCache clamps the lower bucket7..23 and measures its upper neighbour.
            const auto& next=(*dest.looks)[std::min(23,z+1)];
            const float nextHeight=next.height;
            const int first=std::clamp(int(std::floor(std::min(row.height,nextHeight))),7,23);
            const int last=std::clamp(int(std::floor(std::max(row.height,nextHeight))),7,23)+1;
            for(int bucket=first;bucket<=last;++bucket){
                bool exists=false;for(const auto& v:dest.variants)if(v.font==row.font&&v.stretch==row.stretch&&v.trackingBucket==bucket){exists=true;break;}
                if(!exists)dest.variants.push_back({row.font,row.stretch,retain(row.font,row.stretch,source.text,0,(*dest.looks).uppercase[z],bucket,(*dest.looks).wrapGlyphs[z],
                    source.isShield?0:(*dest.looks).expansion[z],(*dest.looks).lineFactor[z]),bucket});}}
    }
    for(const auto& label:ready->labels)for(const auto& variant:label.variants)if(variant.word)distinct.insert(variant.word.get());
    ready->distinctWords=distinct.size();ready->shaped=shaped;ready->nativeBytes=bytes;
    diag::log("text tile id=%s kind=%u labels=%zu words=%zu shaped=%zu rasterised=%zu nativeBytes=%zu shapeRunsTotal=%zu cacheLooks=%zu cacheBytes=%zu cacheArtwork=%zu styleMisses=%zu iconInkRows=%zu priorRunHits=%zu",
        tileId.c_str(),unsigned(mesh.kind),mesh.labels.size(),distinct.size(),shaped,std::size_t(0),bytes,wordCount.load(),lookCount.load(),retainedBytes.load(),artworkCount.load(),styleMisses,iconInkRows.load(),reused);
    return ready;
}
// Purpose: Android onTrimMemory (memory list item 2, 2026-12-14). Invocation: core render thread on a trim signal.
// Contract: drops the process-wide decoded artwork images and memoised looks/road intervals (rebuilt on the next miss);
// shaped-run entries are weak and follow their tiles, the kept ones are dropped. Returns the entry count dropped, for the trim log.
std::size_t trimTextCaches(){std::size_t sheetsFreed=0;{std::lock_guard<std::mutex> lock(sheetMutex);sheetsFreed=releaseIdleSheets(true);}
    runs.forget();
    return artworkImages.clear()+appearances.clear()+roadIntervals.clear()+labelRanks.clear()+arrowLooks.clear()+sheetsFreed;}
}
