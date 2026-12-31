#include "label_gpu.hpp"
#include "label_layout.hpp"
#include "caption_policy.hpp"
#include "diag.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <tuple>
#include <chrono>
namespace iosmaps::core {
namespace {
const std::uint32_t vertexCode[] =
#include "label.vert.inc"
;
const std::uint32_t fragmentCode[] =
#include "label.frag.inc"
;
bool ok(VkResult result,const char* operation,std::string& error){if(result==VK_SUCCESS)return true;error=std::string(operation)+": "+std::to_string(result);return false;}
struct Push { float rotation[4],fill[4],halo[4],sdf[4],retained[4]; };
void rgba(std::uint32_t c,float* out){out[0]=float((c>>16)&255)/255;out[1]=float((c>>8)&255)/255;out[2]=float(c&255)/255;out[3]=float(c>>24)/255;}
}
std::uint32_t VkLabels::memoryType(std::uint32_t bits,VkMemoryPropertyFlags flags){
    if(!memoryKnown_){vkGetPhysicalDeviceMemoryProperties(physical_,&memoryProperties_);memoryKnown_=true;}const auto& properties=memoryProperties_;
    for(unsigned i=0;i<properties.memoryTypeCount;++i)if((bits&(1u<<i))&&(properties.memoryTypes[i].propertyFlags&flags)==flags)return i;
    throw std::runtime_error("label GPU memory type");
}
void VkLabels::release(Buffer& b){if(b.mapped)vkUnmapMemory(device_,b.memory);if(b.buffer)vkDestroyBuffer(device_,b.buffer,nullptr);if(b.memory)vkFreeMemory(device_,b.memory,nullptr);b={};}
bool VkLabels::makeBuffer(Buffer& b,VkDeviceSize bytes,VkBufferUsageFlags usage,const void* source,std::string& error){
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};info.size=bytes;info.usage=usage;
    if(!ok(vkCreateBuffer(device_,&info,nullptr,&b.buffer),"label buffer",error))return false;
    VkMemoryRequirements req;vkGetBufferMemoryRequirements(device_,b.buffer,&req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};alloc.allocationSize=req.size;
    alloc.memoryTypeIndex=memoryType(req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if(!ok(vkAllocateMemory(device_,&alloc,nullptr,&b.memory),"label buffer memory",error)||!ok(vkBindBufferMemory(device_,b.buffer,b.memory,0),"label buffer bind",error)){release(b);return false;}
    b.bytes=req.size;
    if(source){void* mapped=nullptr;if(!ok(vkMapMemory(device_,b.memory,0,bytes,0,&mapped),"label map",error)){release(b);return false;}
        std::memcpy(mapped,source,bytes);vkUnmapMemory(device_,b.memory);}
    return true;
}
VkLabels::~VkLabels(){
    {std::lock_guard<std::mutex> lock(layoutMutex_);layoutStop_=true;}layoutWake_.notify_all();if(layoutThread_.joinable())layoutThread_.join();
    for(auto& b:staging_)release(b);
    for(auto& b:vertices_)release(b);release(indices_);
    if(pipeline_)vkDestroyPipeline(device_,pipeline_,nullptr);if(layout_)vkDestroyPipelineLayout(device_,layout_,nullptr);
    for(auto& p:pages_){if(p.view)vkDestroyImageView(device_,p.view,nullptr);if(p.image)vkDestroyImage(device_,p.image,nullptr);if(p.memory)vkFreeMemory(device_,p.memory,nullptr);}
    if(pool_)vkDestroyDescriptorPool(device_,pool_,nullptr);if(sampler_)vkDestroySampler(device_,sampler_,nullptr);if(descriptors_)vkDestroyDescriptorSetLayout(device_,descriptors_,nullptr);
}
bool VkLabels::init(std::string& error){
    for(auto format:{VK_FORMAT_R8G8_UNORM,VK_FORMAT_R8G8B8A8_UNORM}){VkFormatProperties props;vkGetPhysicalDeviceFormatProperties(physical_,format,&props);
        const auto required=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        if((props.optimalTilingFeatures&required)!=required){error="required label atlas format unsupported";return false;}}
    VkDescriptorSetLayoutBinding binding{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
    VkDescriptorSetLayoutCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};di.bindingCount=1;di.pBindings=&binding;
    if(!ok(vkCreateDescriptorSetLayout(device_,&di,nullptr,&descriptors_),"label descriptors",error))return false;
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,6};VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets=6;pool.poolSizeCount=1;pool.pPoolSizes=&size;if(!ok(vkCreateDescriptorPool(device_,&pool,nullptr,&pool_),"label descriptor pool",error))return false;
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};sampler.magFilter=sampler.minFilter=VK_FILTER_LINEAR;
    sampler.addressModeU=sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;sampler.maxLod=0;
    if(!ok(vkCreateSampler(device_,&sampler,nullptr,&sampler_),"label sampler",error))return false;
    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(Push)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};li.setLayoutCount=1;li.pSetLayouts=&descriptors_;li.pushConstantRangeCount=1;li.pPushConstantRanges=&range;
    if(!ok(vkCreatePipelineLayout(device_,&li,nullptr,&layout_),"label layout",error))return false;
    struct Modules { VkDevice d;VkShaderModule m[2]{};~Modules(){for(auto s:m)if(s)vkDestroyShaderModule(d,s,nullptr);} } modules{device_};
    const std::uint32_t* code[]={vertexCode,fragmentCode};const std::size_t lengths[]={sizeof(vertexCode),sizeof(fragmentCode)};
    VkPipelineShaderStageCreateInfo stages[2]{};
    for(unsigned i=0;i<2;++i){VkShaderModuleCreateInfo si{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};si.codeSize=lengths[i];si.pCode=code[i];
        if(!ok(vkCreateShaderModule(device_,&si,nullptr,&modules.m[i]),"label shader",error))return false;
        stages[i].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;stages[i].stage=i?VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_VERTEX_BIT;stages[i].module=modules.m[i];stages[i].pName="main";}
    VkVertexInputBindingDescription vb{0,sizeof(Vertex),VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[]={{0,0,VK_FORMAT_R16G16_SNORM,0},{1,0,VK_FORMAT_R16G16_UNORM,4}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};vi.vertexBindingDescriptionCount=1;vi.pVertexBindingDescriptions=&vb;vi.vertexAttributeDescriptionCount=2;vi.pVertexAttributeDescriptions=attributes;
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};viewport.viewportCount=viewport.scissorCount=1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};raster.polygonMode=VK_POLYGON_MODE_FILL;raster.cullMode=VK_CULL_MODE_NONE;raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;raster.lineWidth=1;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};samples.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState blend{};blend.blendEnable=VK_TRUE;blend.srcColorBlendFactor=blend.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
    blend.dstColorBlendFactor=blend.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;blend.colorBlendOp=blend.alphaBlendOp=VK_BLEND_OP_ADD;blend.colorWriteMask=15;
    VkPipelineColorBlendStateCreateInfo color{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};color.attachmentCount=1;color.pAttachments=&blend;
    VkDynamicState dynamic[]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};ds.dynamicStateCount=2;ds.pDynamicStates=dynamic;
    VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};pipeline.stageCount=2;pipeline.pStages=stages;pipeline.pVertexInputState=&vi;
    pipeline.pInputAssemblyState=&assembly;pipeline.pViewportState=&viewport;pipeline.pRasterizationState=&raster;pipeline.pMultisampleState=&samples;
    pipeline.pDepthStencilState=&depth;pipeline.pColorBlendState=&color;pipeline.pDynamicState=&ds;pipeline.layout=layout_;pipeline.renderPass=pass_;
    if(!ok(vkCreateGraphicsPipelines(device_,VK_NULL_HANDLE,1,&pipeline,nullptr,&pipeline_),"label pipeline",error))return false;
    std::vector<std::uint16_t> indices;indices.reserve(4096*6);
    for(unsigned i=0;i<4096;++i)for(unsigned j:{0,1,2,2,3,0})indices.push_back(std::uint16_t(4*i+j));
    if(!makeBuffer(indices_,indices.size()*2,VK_BUFFER_USAGE_INDEX_BUFFER_BIT,indices.data(),error))return false;
    for(auto& buffer:vertices_){
        if(!makeBuffer(buffer,4096*4*sizeof(Vertex),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,nullptr,error))return false;
        if(!ok(vkMapMemory(device_,buffer.memory,0,4096*4*sizeof(Vertex),0,&buffer.mapped),"label retained map",error))return false;
    }
    return true;
}
bool VkLabels::makePage(int channels,std::string& error){
    Page p;p.channels=channels;
    if(!createPageImage(p,error))return false;
    pages_.push_back(p);return true;
}
// Purpose: free one empty atlas page (memory list item 4, 2026-12-14). Before this, pages were created up to 4 RG8 + 2
// RGBA8 (16 MiB) and destroyed only at teardown. Invocation: end of prepare when the page has no live or retiring region
// and was last used >2 frames ago (no in-flight frame samples it), and VkLabels::trim. Contract: the descriptor set is
// kept (pool has no free flag) and rewritten by createPageImage when the slot is used again.
void VkLabels::releasePage(Page& p){
    if(p.view)vkDestroyImageView(device_,p.view,nullptr);if(p.image)vkDestroyImage(device_,p.image,nullptr);if(p.memory)vkFreeMemory(device_,p.memory,nullptr);
    p.view=VK_NULL_HANDLE;p.image=VK_NULL_HANDLE;p.memory=VK_NULL_HANDLE;p.bytes=0;p.initialized=false;p.clear=true;p.last=0;
    p.free={{0,0,1024,1024}};
}
VkLabels::TrimStats VkLabels::trim(){
    TrimStats out;
    {std::lock_guard<std::mutex> lock(glyphMutex_);out.glyphs=glyphs_.size();glyphs_.clear();}
    regions_.clear();retired_.clear();units_.clear();
    for(auto& q:quads_){q.used=false;q.dirty=3;}
    {std::lock_guard<std::mutex> lock(layoutMutex_);++layoutGeneration_;nextJob_.reset();doneLayout_.reset();}   // worker drops its order on the new generation
    for(auto& b:staging_)release(b);stagingUsed_[0]=stagingUsed_[1]=0;
    for(auto& p:pages_)if(p.image){out.bytes+=p.bytes;++out.pages;releasePage(p);}
    return out;
}
bool VkLabels::createPageImage(Page& p,std::string& error){
    const int channels=p.channels;
    auto cleanup=[&](){if(p.view)vkDestroyImageView(device_,p.view,nullptr);if(p.image)vkDestroyImage(device_,p.image,nullptr);if(p.memory)vkFreeMemory(device_,p.memory,nullptr);
        p.view=VK_NULL_HANDLE;p.image=VK_NULL_HANDLE;p.memory=VK_NULL_HANDLE;};
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};image.imageType=VK_IMAGE_TYPE_2D;image.format=channels==2?VK_FORMAT_R8G8_UNORM:VK_FORMAT_R8G8B8A8_UNORM;
    image.extent={1024,1024,1};image.mipLevels=image.arrayLayers=1;image.samples=VK_SAMPLE_COUNT_1_BIT;image.tiling=VK_IMAGE_TILING_OPTIMAL;
    image.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
    if(!ok(vkCreateImage(device_,&image,nullptr,&p.image),"label atlas image",error))return false;
    VkMemoryRequirements req;vkGetImageMemoryRequirements(device_,p.image,&req);VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};alloc.allocationSize=req.size;alloc.memoryTypeIndex=memoryType(req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if(!ok(vkAllocateMemory(device_,&alloc,nullptr,&p.memory),"label atlas memory",error)||!ok(vkBindImageMemory(device_,p.image,p.memory,0),"label atlas bind",error)){cleanup();return false;}p.bytes=req.size;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};view.image=p.image;view.viewType=VK_IMAGE_VIEW_TYPE_2D;view.format=image.format;view.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    if(!ok(vkCreateImageView(device_,&view,nullptr,&p.view),"label atlas view",error)){cleanup();return false;}
    VkDescriptorSetAllocateInfo sets{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};sets.descriptorPool=pool_;sets.descriptorSetCount=1;sets.pSetLayouts=&descriptors_;
    // A released slot keeps its set (the pool cannot free single sets); it is rewritten here before any draw binds it.
    if(!p.set&&!ok(vkAllocateDescriptorSets(device_,&sets,&p.set),"label atlas set",error)){cleanup();return false;}
    VkDescriptorImageInfo info{sampler_,p.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet=p.set;write.dstBinding=0;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;write.pImageInfo=&info;
    vkUpdateDescriptorSets(device_,1,&write,0,nullptr);return true;
}
// Purpose: upload admitted glyphs/artwork into shared pages, with individually reusable slots.
// Invocation: frame preparation after its slot fence. Contract: one transparent border per allocation;
// glyph eviction retires its rectangle for both in-flight slots before reuse. Existing page/transfer caps stay.
// Verification: Actions cache-slot policy and real tour; no platform or raster work on this caller.
bool VkLabels::upload(VkCommandBuffer cmd,unsigned slot,std::uint64_t frame,const Word& word,Region& region,Stats& stats,std::string& error){
    auto found=regions_.find(word.key);if(found!=regions_.end()){region=found->second;pages_[region.page].last=frame;return true;}
    const int w=word.width+2,h=word.height+2;
    const auto bytes=std::size_t(w)*h*word.channels;
    if(stats.uploadedBytes+bytes>1024*1024){stats.retry=true;++stats.pending;return false;}
    // Room in this slot's upload buffer (4-byte aligned copy offsets); checked before any page state changes.
    static constexpr VkDeviceSize kStagingBytes=1024*1024+256*1024;
    auto& staging=staging_[slot];const std::size_t offset=(stagingUsed_[slot]+3)&~std::size_t(3);
    if(offset+bytes>kStagingBytes){stats.retry=true;++stats.pending;return false;}
    if(!staging.buffer){if(!makeBuffer(staging,kStagingBytes,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,nullptr,error))return false;
        if(!ok(vkMapMemory(device_,staging.memory,0,VK_WHOLE_SIZE,0,&staging.mapped),"label staging map",error)){release(staging);return false;}}
    unsigned selected=unsigned(pages_.size());std::size_t freeIndex=0;
    auto fits=[&](Page& p){for(std::size_t i=0;i<p.free.size();++i)if(p.free[i][2]>=w&&p.free[i][3]>=h){freeIndex=i;return true;}return false;};
    unsigned count=0;
    for(unsigned i=0;i<pages_.size();++i)if(pages_[i].channels==word.channels){++count;if(selected==pages_.size()&&pages_[i].image&&fits(pages_[i]))selected=i;}
    if(selected==pages_.size()){
        unsigned spare=unsigned(pages_.size()); // a released slot (memory list item 4) is reused before a new one
        for(unsigned i=0;i<pages_.size();++i)if(pages_[i].channels==word.channels&&!pages_[i].image){spare=i;break;}
        if(spare!=pages_.size()){if(!createPageImage(pages_[spare],error))return false;selected=spare;}
        else if(count<unsigned(word.channels==2?4:2)){if(!makePage(word.channels,error))return false;selected=unsigned(pages_.size()-1);}
        else {for(unsigned i=0;i<pages_.size();++i)if(pages_[i].channels==word.channels&&pages_[i].last+2<frame){selected=i;break;}
            if(selected==pages_.size()){retirementPending_=true;++stats.pending;return false;}
            auto& p=pages_[selected];p.free={{0,0,1024,1024}};p.clear=true;
            for(auto i=regions_.begin();i!=regions_.end();)if(i->second.page==selected)i=regions_.erase(i);else ++i;
            retired_.erase(std::remove_if(retired_.begin(),retired_.end(),[&](const auto& r){return r.region.page==selected;}),retired_.end());
        }
    }
    auto& p=pages_[selected];if(!fits(p)){error="glyph exceeds atlas page";return false;}
    const auto rect=p.free[freeIndex];p.free.erase(p.free.begin()+freeIndex);
    const int x=rect[0]+1,y=rect[1]+1;
    if(rect[2]>w)p.free.push_back({rect[0]+w,rect[1],rect[2]-w,h});
    if(rect[3]>h)p.free.push_back({rect[0],rect[1]+h,rect[2],rect[3]-h});
    p.last=frame;
    auto* bordered=static_cast<std::uint8_t*>(staging.mapped)+offset;std::memset(bordered,0,bytes); // host-coherent memory
    for(int row=0;row<word.height;++row)std::memcpy(bordered+((std::size_t(row)+1)*w+1)*word.channels,
        word.pixels.data()+std::size_t(row)*word.width*word.channels,std::size_t(word.width)*word.channels);
    stagingUsed_[slot]=offset+bytes;
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};barrier.srcAccessMask=p.initialized?VK_ACCESS_SHADER_READ_BIT:0;barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout=p.initialized?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_UNDEFINED;barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;barrier.image=p.image;barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    vkCmdPipelineBarrier(cmd,p.initialized?VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    if(p.clear){VkClearColorValue clear{};vkCmdClearColorImage(cmd,p.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&clear,1,&barrier.subresourceRange);
        VkMemoryBarrier order{VK_STRUCTURE_TYPE_MEMORY_BARRIER};order.srcAccessMask=order.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&order,0,nullptr,0,nullptr);p.clear=false;}
    VkBufferImageCopy copy{};copy.bufferOffset=offset;copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageOffset={x-1,y-1,0};copy.imageExtent={unsigned(w),unsigned(h),1};
    vkCmdCopyBufferToImage(cmd,staging.buffer,p.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);p.initialized=true;
    region={selected,x,y,word.width,word.height};regions_.emplace(word.key,region);stats.uploadedBytes+=bytes;return true;
}
// Purpose: place shared glyph quads from immutable Android-shaped runs.
// Invocation: demanded frame after the slot fence. Contract: frame LRU stamps every glyph use; default
// VectorKit256/1023/200 eviction releases CPU images and retires individual atlas slots. Road baseline is
// baseline-.5*lineHeight. Every supported device uses actual glyph IDs, including colour glyphs.
// Verification: Actions production glyph/coverage/platform fixtures and actual tour screenshots/counters.
bool VkLabels::prepare(VkCommandBuffer cmd,unsigned slot,std::uint64_t frame,const std::vector<Tile>& tiles,const CameraState& camera,FrameClock& clock,FadeTotals& totals,bool layoutChanged,Stats& stats,std::string& error){
    // zoomShift: on the globe the distance-equivalent zoom (camera.hpp), so label zoom cut-offs do not change mid-pan.
    const float cameraZoom=float(camera.zoom+camera.zoomShift);
    const auto width=unsigned(camera.widthPx),height=unsigned(camera.heightPx);
    camera_=camera;clock_=&clock;totals_=&totals;completedShowMs_=completedHideMs_=-1;
    stagingUsed_[slot]=0;receipts_.clear();retirementPending_=false;
    auto touchGlyph=[&](const std::string& key){std::lock_guard<std::mutex> lock(glyphMutex_);return glyphs_.touch(key,frame);};
    // Purpose: tick retained units without layout/raster/buffer work on animation-only frames.
    // Invocation: the same acquired-frame clock as tiles. Contract: one unit alpha, source zoom cutoff,
    // active glyph/page references stamped before LRU retirement. Verification: presented fade receipts/CI.
    for(auto it=units_.begin();it!=units_.end();){auto& unit=it->second;
        if(unit.inheritTile){for(const auto& tile:tiles)if(tile.family==unit.family&&tile.revision==unit.revision){unit.tileAlpha=tile.opacity;break;}
            if(unit.tileAlpha>=1)unit.inheritTile=false;}
        const bool active=unit.fade.active();unit.fade.advance(clock.dt,cameraZoom,totals);
        if(active&&!unit.fade.active()){
            auto& duration=unit.fade.state==LabelFade::State::Visible?completedShowMs_:completedHideMs_;
            duration=std::max(duration,(clock.now-unit.fade.started)*1000);
        }
        if(unit.fade.state==LabelFade::State::Hidden){for(auto q:unit.quads)quads_[q].used=false;it=units_.erase(it);continue;}
                for(const auto& key:unit.images){if(key.rfind("glyph:",0)==0&&!touchGlyph(key))layoutChanged=true;auto region=regions_.find(key);if(region==regions_.end())layoutChanged=true;else pages_[region->second.page].last=frame;}
        ++it;
    }
    bool releasedSlots=false;
    for(auto it=retired_.begin();it!=retired_.end();)if(it->frame+2<frame){
        const auto r=it->region;pages_[r.page].free.push_back({r.x-1,r.y-1,r.w+2,r.h+2});it=retired_.erase(it);
        releasedSlots=true;
    }else ++it;
    // Merge adjacent free rectangles; fragmentation must not strand evicted glyph slots.
    if(releasedSlots)for(auto& p:pages_){bool merged=true;while(merged){merged=false;
        for(std::size_t i=0;i<p.free.size()&&!merged;++i)for(std::size_t j=i+1;j<p.free.size();++j){
            auto a=p.free[i],b=p.free[j];
            if(a[1]==b[1]&&a[3]==b[3]&&(a[0]+a[2]==b[0]||b[0]+b[2]==a[0]))a={std::min(a[0],b[0]),a[1],a[2]+b[2],a[3]};
            else if(a[0]==b[0]&&a[2]==b[2]&&(a[1]+a[3]==b[1]||b[1]+b[3]==a[1]))a={a[0],std::min(a[1],b[1]),a[2],a[3]+b[3]};
            else continue;
            p.free[i]=a;p.free.erase(p.free.begin()+j);merged=true;break;
        }}}
    if(!width||!height)return true;
    if(!width||!height)return true;
    // Item 7 (owner 2026-12-21 "label setup on the drawing thread"): the layout (rank order, projection, road letters,
    // collision, glyph requests) runs on layoutThread_ from a snapshot; this thread only commits finished results (atlas
    // uploads, quad slots, fades). Placed names keep their own layout camera, so draw() moves them with the map meanwhile.
    if(layoutChanged){auto job=std::make_unique<LayoutJob>();job->frame=frame;job->tiles=tiles;job->camera=camera;
        job->globeOn=globeOn_;job->globeView=globeView_;job->elevation=elevation_;job->elevationLift=elevationLift_;job->elevationZero=elevationZero_;job->hideIcons=hideIcons_;job->hidePlace=hidePlace_;job->floors=floors_;
        // MeshStyle.text is replaced on this thread when new text arrives; the worker reads this frame's pointers only.
        for(auto& t:job->tiles){t.text=t.style->text;if(t.globe)t.globe=&job->globeView;}
        {std::lock_guard<std::mutex> lock(layoutMutex_);job->generation=layoutGeneration_;nextJob_=std::move(job);}
        layoutWake_.notify_one();}
    std::unique_ptr<LayoutResult> done;
    {std::lock_guard<std::mutex> lock(layoutMutex_);if(doneLayout_&&doneLayout_->generation==layoutGeneration_)done=std::move(doneLayout_);else doneLayout_.reset();}
    if(done&&!commit(cmd,slot,frame,*done,clock,totals,stats,error))return false;
    stats.roads=stats.places=stats.pois=stats.shields=stats.quads=0;
    for(const auto& [key,unit]:units_){if(unit.kind==3)++stats.shields;else if(unit.kind==2)++stats.pois;else if(unit.kind==1)++stats.places;else ++stats.roads;
        stats.quads+=unit.quads.size();}
    for(unsigned i=0;i<quads_.size();++i){auto& q=quads_[i];if(q.used&&(q.dirty&(1u<<slot))){
        std::memcpy(static_cast<Vertex*>(vertices_[slot].mapped)+4*i,q.vertices.data(),sizeof(q.vertices));q.dirty&=~(1u<<slot);}}
    std::unique_lock<std::mutex> glyphLock(glyphMutex_);
    stats.evictions=glyphs_.finishFrame(frame,[&](const auto& key,const auto&){auto found=regions_.find(key);
        if(found!=regions_.end()){retired_.push_back({found->second,frame});regions_.erase(found);}});
    stats.glyphs=glyphs_.size();
    glyphs_.each([&](const auto&,const auto& cell){if(cell->state.load(std::memory_order_acquire)==1)stats.glyphBytes+=cell->image.pixels.size();});
    glyphLock.unlock();
    const auto rasters=glyphRasterCount();stats.rasters=rasters-lastRasterCount_;lastRasterCount_=rasters;
    if(stats.evictions||stats.rasters)diag::log("glyph frame=%llu size=%zu evictions=%zu rasters=%zu bytes=%zu",static_cast<unsigned long long>(frame),stats.glyphs,stats.evictions,stats.rasters,stats.glyphBytes);
    // Memory list item 4 (2026-12-14): free every atlas page that holds no live or retiring region and that no in-flight
    // frame can sample (last use > 2 frames ago). Pages were previously never freed (phone sat at 16.5 MB of text memory).
    {std::vector<std::size_t> live(pages_.size(),0);
        for(const auto& [key,r]:regions_)++live[r.page];
        for(const auto& r:retired_)++live[r.region.page];
        std::size_t freedPages=0,freedBytes=0;
        for(std::size_t i=0;i<pages_.size();++i){auto& p=pages_[i];
            if(p.image&&!live[i]&&p.last+2<frame){freedBytes+=p.bytes;++freedPages;releasePage(p);}}
        if(freedPages)diag::log("label atlas pages released=%zu MB=%.2f",freedPages,freedBytes/1048576.0);}
    if(retirementPending_&&std::any_of(pages_.begin(),pages_.end(),[&](const auto& p){return p.last<frame;}))stats.retry=true;
    uploadedTotal_+=stats.uploadedBytes;stats.uploadedBytes=uploadedTotal_;
    for(auto& p:pages_)stats.atlasBytes+=p.bytes;stats.gpuBytes=stats.atlasBytes+indices_.bytes;
    for(const auto& b:vertices_)stats.gpuBytes+=b.bytes;for(const auto& b:staging_)stats.gpuBytes+=b.bytes;
    return true;
}
// Item 7: worker-thread layout. Invocation: layoutLoop only. Contract: reads the job snapshot (tiles hold their MeshStyle and
// LabelData), the worker-owned candidate order and the glyph cache under glyphMutex_; writes only `out`. No Vulkan calls.
void VkLabels::layout(LayoutJob& job,LayoutResult& out){
    const auto& tiles=job.tiles;const auto& camera=job.camera;const auto frame=job.frame;
    const float cameraZoom=float(camera.zoom+camera.zoomShift),density=camera.density;
    const auto width=unsigned(camera.widthPx),height=unsigned(camera.heightPx);
    out.generation=job.generation;out.camera=camera;
    if(!width||!height)return;
    if(job.generation!=candidateGeneration_){candidateGeneration_=job.generation;candidates_.clear();candidateSources_.clear();candidateTexts_.clear();roadKeeps_.clear();pointKeeps_.clear();signKeeps_.clear();}
    auto useGlyph=[&](const std::string& key,const Word& run,const PositionedGlyph& glyph,int bucket){
        std::lock_guard<std::mutex> lock(glyphMutex_);return glyphs_.use(key,frame,[&]{return requestGlyph(run,glyph,bucket);});};
    std::size_t plannedQuads=0;
    const float boundedZoom=std::clamp(float(labelZoom(cameraZoom)),0.f,23.f);
    const float signZoom=std::floor(std::clamp(cameraZoom,0.f,23.f));   // road signs: their first zoom fits the pictures only one step earlier; why is not known
    const int zoom=int(std::floor(boundedZoom));const float zoomFraction=boundedZoom-zoom;
    bool sameSources=candidateSources_.size()==tiles.size();
    for(std::size_t i=0;sameSources&&i<tiles.size();++i)sameSources=candidateSources_[i]==tiles[i].style&&
        candidateTexts_[i].lock().get()==tiles[i].text.get();
    if(!sameSources){candidateSources_.clear();candidateTexts_.clear();candidates_.clear();
        for(std::size_t t=0;t<tiles.size();++t){candidateSources_.push_back(tiles[t].style);candidateTexts_.push_back(tiles[t].text);
            for(std::size_t i=0;i<tiles[t].style->labels.size();++i)candidates_.push_back({t,i});}
        sortedZoom_=-1;}
    // iOS LabelCollider::collideItems places labels in LabelCollisionItem::outranksItem order (0x1b689e744): style priority
    // (PID157, lower first, none = last), then min zoom, then PID158, then a stable source order.
    if(sortedZoom_!=zoom){sortedZoom_=zoom;
        auto key=[&](const Candidate& c){const auto* text=tiles[c.tile].text.get();
            const PreparedLabel* r=text&&c.index<text->labels.size()?&text->labels[c.index]:nullptr;
            return std::make_tuple(r&&r->ranks?r->ranks->priority[zoom]:0xffffffffu,r?r->minZoom:252.f,r&&r->ranks?r->ranks->tie[zoom]:0.f,c.tile,c.index);};
        std::sort(candidates_.begin(),candidates_.end(),[&](const Candidate& a,const Candidate& b){return key(a)<key(b);});}
    LabelCollision collision;collision.reset(12*density,int(width),int(height));
    // Street names keep their place (label_gpu.hpp RoadKeep): where each name of the last layouts is on this picture; gone when off screen or
    // not placed for 60 layouts. Among equally ranked pieces of that street the one nearest to that place goes first.
    // Been/Daiches/Yap 2006: a name's place changes continuously; MapLibre CrossTileSymbolIndex: same text, same spot = same name.
    constexpr double pi=3.14159265358979323846;
    const double zeroH=job.elevationZero*job.elevationLift;
    const auto over=[&](double h){return overZero(h,zeroH,job.elevationLift>0);};
    const auto latOf=[](double y){return 2*std::atan(std::exp(pi*(1-2*y)))-pi/2;};
    const auto worldOf=[](const Tile& t,double qx,double qy){const double n=std::ldexp(1.0,t.source.z);
        return std::array<double,2>{(t.source.x+qx/32767.0*t.quant[0]+t.quant[2])/n,(t.source.y+1-(qy/32767.0*t.quant[1]+t.quant[3]))/n};};
    ++layoutCount_;
    const auto time=std::chrono::steady_clock::now();
    if(std::abs(camera.zoom-layoutZoom_)>1e-4){layoutZoom_=camera.zoom;zoomMoved_=time;}
    const bool zoomRests=std::chrono::duration<double>(time-zoomMoved_).count()>=kZoomRest;
    for(auto* keeps:{&roadKeeps_,&pointKeeps_,&signKeeps_})for(auto it=keeps->begin();it!=keeps->end();){auto& k=it->second;bool on=true;
        if(job.globeOn)globe::project(job.globeView,latOf(k.y),2*pi*k.x-pi,over(k.h),k.px,k.py,on);
        else{k.px=float((k.x-camera.cx)*camera.pixelsPerWorld()+width/2.);k.py=float((k.y-camera.cy)*camera.pixelsPerWorld()*camera.groundCos()+height/2.);}
        on=on&&k.px>=0&&k.py>=0&&k.px<float(width)&&k.py<float(height)&&(keeps==&roadKeeps_||layoutCount_-k.layout<=2);
        if(on)++it;else it=keeps->erase(it);}
    // The name under the open place's pin is drawn by the app (ResultPinMotion.kt: 13 sp bold, at most two lines of 130 dp, from 5 dp under the place): it
    // keeps its room, so no name of the map lies on it.
    if(!job.hidePlace.name.empty()){float px=0,py=0;bool on=true;
        if(job.globeOn)globe::project(job.globeView,latOf(job.hidePlace.y),2*pi*job.hidePlace.x-pi,0,px,py,on);
        else{px=float((job.hidePlace.x-camera.cx)*camera.pixelsPerWorld()+width/2.);py=float((job.hidePlace.y-camera.cy)*camera.pixelsPerWorld()*camera.groundCos()+height/2.);}
        const float wide=float(job.hidePlace.name.size())*7.5f,half=std::min(wide,130.f)/2*density,high=(wide>130?38.f:22.f)*density;
        if(on)collision.admit({px-half,py,px+half,py+high});}
    std::vector<Candidate> nearestFirst;
    if(!roadKeeps_.empty()){
        struct Piece { double away;std::size_t slot; };
        std::map<std::tuple<const RoadKeep*,std::uint32_t,float,float>,std::vector<Piece>> streets;
        for(std::size_t i=0;i<candidates_.size();++i){const auto& c=candidates_[i];const auto& t=tiles[c.tile];const auto& source=t.style->labels[c.index];
            if(source.point||source.isShield||source.arrow||!t.text||c.index>=t.text->labels.size()||source.path.start+std::uint64_t(source.path.count)>t.style->labelPoints.size())continue;
            const auto& r=t.text->labels[c.index];double nearest=1e9;auto keep=roadKeeps_.end();
            for(int place=0;place<kNamePlaces;++place){const auto known=roadKeeps_.find(roadKey(source.text,place));if(known==roadKeeps_.end())continue;
            double best=1e9;std::array<double,2> last{};
            for(unsigned j=0;j<source.path.count;++j){const auto p=t.style->labelPoints[source.path.start+j];const auto w=worldOf(t,p.x,p.y);
                if(j){const double dx=w[0]-last[0],dy=w[1]-last[1],len=dx*dx+dy*dy;
                    const double f=len>0?std::clamp(((known->second.x-last[0])*dx+(known->second.y-last[1])*dy)/len,0.0,1.0):0;
                    best=std::min(best,std::hypot(last[0]+dx*f-known->second.x,last[1]+dy*f-known->second.y));}
                last=w;}
            if(keep==roadKeeps_.end()||best<nearest){nearest=best;keep=known;}}
            if(keep==roadKeeps_.end())continue;
            streets[{&keep->second,r.ranks?r.ranks->priority[zoom]:0xffffffffu,r.minZoom,r.ranks?r.ranks->tie[zoom]:0.f}].push_back({nearest,i});}
        nearestFirst=candidates_;
        std::vector<char> shown(candidates_.size());   // a piece of a street whose name was on screen in the last layout
        for(auto& [key,pieces]:streets){if(std::get<0>(key)->layout+1==layoutCount_)for(const auto& p:pieces)shown[p.slot]=1;
            if(pieces.size()<2)continue;auto byPlace=pieces;
            std::stable_sort(byPlace.begin(),byPlace.end(),[](const Piece& a,const Piece& b){return a.away<b.away;});
            for(std::size_t i=0;i<pieces.size();++i)nearestFirst[pieces[i].slot]=candidates_[byPlace[i].slot];}
        // Equal rank: names already on screen go before new ones, else the order of the tiles decides again after every tile change.
        const auto rankOf=[&](const Candidate& c){const auto* text=tiles[c.tile].text.get();const PreparedLabel* r=text&&c.index<text->labels.size()?&text->labels[c.index]:nullptr;
            return std::make_tuple(r&&r->ranks?r->ranks->priority[zoom]:0xffffffffu,r?r->minZoom:252.f,r&&r->ranks?r->ranks->tie[zoom]:0.f);};
        std::vector<Candidate> before,after;
        for(std::size_t i=0;i<nearestFirst.size();){const auto rank=rankOf(nearestFirst[i]);std::size_t j=i;before.clear();after.clear();
            for(;j<nearestFirst.size()&&rankOf(nearestFirst[j])==rank;++j)(shown[j]?before:after).push_back(nearestFirst[j]);
            if(!before.empty()&&!after.empty()){std::copy(before.begin(),before.end(),nearestFirst.begin()+std::ptrdiff_t(i));
                std::copy(after.begin(),after.end(),nearestFirst.begin()+std::ptrdiff_t(i+before.size()));}
            i=j;}
    }
    using Quad=LayoutQuad;
    auto rect=[](float x,float y,float w,float h,const Word* image,float edge){return Quad{{x,x+w,x+w,x},{y,y,y+h,y+h},0,float(image->width),0,float(image->height),image,edge};};
    std::set<std::string> seen;
    // Purpose: reuse candidate scratch storage instead of allocating it for every label during gestures.
    // Invocation: one prepare layout pass, on the render thread. Contract: clear elements before each
    // candidate; only copied vertices/regions/keys escape. Glyph references release on clear, and all
    // capacity releases at the end of this layout, so no persistent cache or cross-frame growth is added.
    // Verification: existing road/collision/glyph checks and source lifetime review; phone timing via upload.
    std::vector<std::array<float,2>> path;
    std::vector<Letter> letters;
    std::vector<Quad> quads;
    std::vector<std::shared_ptr<GlyphCell>> held;
    Word tracked; // reuse interpolation vector capacity across candidates in this layout
    std::vector<LabelTap::Badge> badgeBoxes;
    std::vector<std::array<float,3>> shadeLines;   // lines of a place's name on the screen: left, top, right
    std::vector<float> spots;
    std::unordered_map<std::string,std::vector<std::array<float,2>>> namePlaces;   // where a street's name already is on this picture
    // The signs of one road stand in a row along it, kSignGap apart, all of them or none (MultipleShieldLabelPart::placeShieldsOnPath 0x1b67bb6e4).
    // MEASURED on an iPhone picture (sim-art/live-20261221/ios_nyc_city_shields.jpg): gap 15 points, signs 18 points high = Apple's
    // drawings of size 3 (table 0x1b7739d30 of LabelStyle::shieldIcon 0x1b68ed31c), which road-signs.webp holds.
    constexpr float kSignGap=15;
    struct SignPlan { std::size_t first=0;std::vector<std::array<float,2>> at;std::string identity;bool stays=false; };
    std::map<std::pair<std::size_t,std::size_t>,SignPlan> signPlans;std::set<std::string> signsShown;
    // Every street once in the order of rank; then further places for the names that found one.
    std::vector<Candidate> order=nearestFirst.empty()?candidates_:nearestFirst;const std::size_t once=order.size();
    // One way arrows take the room that names, signs and icons leave (OURS: Apple ranks them like the name of their street).
    std::stable_partition(order.begin(),order.end(),[&](const Candidate& c){return !tiles[c.tile].style->labels[c.index].arrow;});
    for(int again=1;again<kNamePlaces;++again)for(std::size_t i=0;i<once;++i){const auto& l=tiles[order[i].tile].style->labels[order[i].index];
        if(!l.point&&!l.isShield&&!l.arrow)order.push_back(order[i]);}
    for(std::size_t turn=0;turn<order.size();++turn){const Candidate candidate=order[turn];const auto& t=tiles[candidate.tile];if(!t.text)continue;
        const auto& source=t.style->labels[candidate.index];const auto& ready=t.text->labels[candidate.index];
        if(turn>=once){const auto known=namePlaces.find(source.text);if(known==namePlaces.end()||known->second.empty()||known->second.size()>=std::size_t(kNamePlaces))continue;}
        // Text is prepared for one whole zoom at a time. Until the text of a new zoom step is there, the step before (or after) is used at its
        // near end, which is the same size; without it every name faded out at each step.
        int row=zoom;
        if(const auto made=t.text->preparedZooms;made&&!(made>>zoom&1u))for(int d=1;d<24&&row==zoom;++d){
            if(zoom>=d&&(made>>(zoom-d)&1u))row=zoom-d;else if(zoom+d<24&&(made>>(zoom+d)&1u))row=zoom+d;}
        if(source.arrow&&!(ready.arrows&&ready.arrows->half[zoom]>0&&ready.artwork))continue;
        const float rowPart=row==zoom?zoomFraction:row<zoom?1.f:0.f;
        if(source.floor&&!(source.floor<=t.style->floors.size()&&job.floors.shows(t.style->floors[source.floor-1])))continue;   // a name on another floor
        if((job.hideIcons&&placeNames(t.style->kind)&&!source.sign)||(job.hidePlace.id&&source.place==job.hidePlace.id))continue;
        if(!source.place&&source.point&&source.path.count&&source.path.start<t.style->labelPoints.size()&&!job.hidePlace.name.empty()){   // no id: the same name on the same spot
            const auto p=t.style->labelPoints[source.path.start];const auto w=worldOf(t,p.x,p.y);
            if(std::hypot(w[0]-job.hidePlace.x,w[1]-job.hidePlace.y)<job.hidePlace.reach&&bareName(source.text)==job.hidePlace.name)continue;}
        tracked.cuts.clear();tracked.glyphs.clear();
        path.clear();letters.clear();quads.clear();held.clear();badgeBoxes.clear();shadeLines.clear();
        if(const float at=source.isShield?signZoom:float(zoom);at<std::max(float(source.minZoom),ready.minZoom)||at>=ready.endZoom||source.path.start+std::uint64_t(source.path.count)>t.style->labelPoints.size()||!source.path.count)continue;
        path.reserve(source.path.count);
        bool hidden=false;double firstLat=0,firstLon=0;
        // Terrain-on in the 3D-button view (globe-near, owner 2026-12-21): a point label / pin is projected at its ground
        // metres * G (elevationLift_ = G there) above WGS84, like the raised street ground under it.
        const double groundH=source.point&&t.globe&&job.elevationLift>0?double(groundMetres(t,t.style->labelPoints[source.path.start],job.elevation,float(job.elevationZero)))*job.elevationLift:0.0;
        // Street names rise with their street, point by point (owner 2026-12-25 "Centr Park w not pin": at sea level they slid off it in 3D).
        const bool raisedRoad=!source.point&&t.globe&&job.elevationLift>0;
        const auto roadH=[&](LabelPoint p){return raisedRoad?double(groundMetres(t,p,job.elevation,float(job.elevationZero)))*job.elevationLift:0.0;};
        for(unsigned j=0;j<source.path.count;++j){const auto p=t.style->labelPoints[source.path.start+j];
            if(t.globe){
                // Globe (GLOBE_SPEC L239, VectorKit 0x1b70ca0e4): tile point (tile units, y up = north) -> Mercator ->
                // longitude / inverse-Mercator latitude -> WGS84 ECEF at height 0 -> screen. A point behind the
                // horizon hides the whole label (OURS; iOS evaluateWorldPoint 0x1b67bc2d8 also fades near the limb).
                const double n=std::ldexp(1.0,t.source.z),pi=3.14159265358979323846;
                const double u=p.x/32767.0*t.quant[0]+t.quant[2],v=p.y/32767.0*t.quant[1]+t.quant[3];
                const double X=(t.source.x+u)/n,Y=(t.source.y+1-v)/n;
                float px=0,py=0;bool visible=false;
                const double lat=2*std::atan(std::exp(pi*(1-2*Y)))-pi/2,lon=2*pi*X-pi;
                if(j==0){firstLat=lat;firstLon=lon;}
                globe::project(*t.globe,lat,lon,over(raisedRoad?roadH(p):groundH),px,py,visible);
                if(!visible){hidden=true;break;}
                path.push_back({px,py});continue;}
            path.push_back({((p.x/32767.f*t.quant[0]+t.quant[2])*t.transform[0]+t.transform[2]+1)*width/2,
                            ((p.y/32767.f*t.quant[1]+t.quant[3])*t.transform[1]+t.transform[3]+1)*height/2});}
        if(hidden||path.empty())continue;
        if(!source.point){std::array<float,4> all={path[0][0],path[0][1],path[0][0],path[0][1]};   // a street beside the picture
            for(const auto& q:path)all={std::min(all[0],q[0]),std::min(all[1],q[1]),std::max(all[2],q[0]),std::max(all[3],q[1])};
            if(all[2]<t.clip[0]||all[3]<t.clip[1]||all[0]>=t.clip[2]||all[1]>=t.clip[3])continue;}
        // Terrain-on step 3: a point label / pin rises with the ground under it (groundLiftPx); the tile clip still tests
        // the ground anchor, so a raised label stays owned by its own tile.
        const float lift=source.point&&!t.globe&&job.elevationLift>0?groundLiftPx(t,t.style->labelPoints[source.path.start],job):0.f;
        if(lift!=0)for(auto& q:path)q[1]-=lift;
        // oneWayArrow — grey arrows along a one way street, turned the way the traffic goes.
        if(source.arrow){
            float length=0;for(std::size_t i=1;i<path.size();++i)length+=std::hypot(path[i][0]-path[i-1][0],path[i][1]-path[i-1][1]);
            if(!(length>0))continue;
            // The room the name of the street needs. OURS: half its letter height per letter; Apple guesses from the number of letters too.
            const float letterHigh=ready.looks?(*ready.looks)[zoom].height:0;
            const float name=.5f*letterHigh*float(std::count_if(source.text.begin(),source.text.end(),[](char c){return (c&0xc0)!=0x80;}));
            const float most=std::max(10.f,(float(width)+float(height))/density*.375f);
            arrowSpots(length/density,name,std::clamp(ready.arrows->every[zoom],10.f,most),spots);
            const float half=ready.arrows->half[zoom]*density;
            const auto start=worldOf(t,t.style->labelPoints[source.path.start].x,t.style->labelPoints[source.path.start].y);
            const std::string street="arrow:"+source.text+":"+std::to_string(std::llround(start[0]*1e8))+","+std::to_string(std::llround(start[1]*1e8));
            for(std::size_t s=0;s<spots.size();++s){
                const auto mid=pointOnRoad(path,spots[s]),back=pointOnRoad(path,std::max(0.f,spots[s]-half/length)),front=pointOnRoad(path,std::min(1.f,spots[s]+half/length));
                if(mid[0]<t.clip[0]||mid[1]<t.clip[1]||mid[0]>=t.clip[2]||mid[1]>=t.clip[3]||plannedQuads>=4096)continue;
                const float dx=front[0]-back[0],dy=front[1]-back[1],chord=std::hypot(dx,dy);
                if(!(chord>=.9f*2*half))continue;   // the street bends too much here
                const float cx=(front[0]+back[0])/2,cy=(front[1]+back[1])/2,tx=dx/chord,ty=dy/chord;
                const float wide=half*(std::abs(tx)+.43f*std::abs(ty)),high=half*(std::abs(ty)+.43f*std::abs(tx));   // the arrow fills 43 % of the picture's height
                const std::string identity=street+"#"+std::to_string(s);
                if(seen.count(identity)||!collision.admit({cx-wide,cy-high,cx+wide,cy+high}))continue;
                seen.insert(identity);
                Quad q{{},{},0,float(ready.artwork->width),0,float(ready.artwork->height),ready.artwork.get(),.5f};
                const float xs[]={-half,half,half,-half},ys[]={-half,-half,half,half};
                for(int j=0;j<4;++j){q.x[j]=cx+tx*xs[j]-ty*ys[j];q.y[j]=cy+ty*xs[j]+tx*ys[j];}
                PlannedUnit planned;planned.identity=identity;planned.family=t.family;planned.revision=t.revision;planned.opacity=t.opacity;
                planned.anchorX=cx;planned.anchorY=cy;planned.globe=t.globe!=nullptr;planned.text=t.text;planned.quads.push_back(q);++plannedQuads;
                const auto ground=[&](float x,float y){const auto spot=nearestOnRoad(path,x,y);float left=spot.fraction*spot.length;std::size_t i=1;float len=0;
                    for(;i<path.size();++i){len=std::hypot(path[i][0]-path[i-1][0],path[i][1]-path[i-1][1]);if(left<=len||i+1==path.size())break;left-=len;}
                    const double f=len>0?std::clamp(left/len,0.f,1.f):0;const auto a=t.style->labelPoints[source.path.start+i-1],b=t.style->labelPoints[source.path.start+i];
                    const auto w=worldOf(t,a.x+(double(b.x)-a.x)*f,a.y+(double(b.y)-a.y)*f);return std::array<double,3>{w[0],w[1],roadH(a)};};
                if(planned.globe){const auto at=ground(cx,cy);float px=0,py=0;bool on=false;planned.lat=latOf(at[1]);planned.lon=2*pi*at[0]-pi;planned.h=at[2];
                    globe::project(*t.globe,planned.lat,planned.lon,over(planned.h),px,py,on);planned.offX=cx-px;planned.offY=cy-py;
                    float ex[2],ey[2];for(int e=0;e<2;++e){const auto w=ground(e?front[0]:back[0],e?front[1]:back[1]);
                        planned.ends.lat[e]=latOf(w[1]);planned.ends.lon[e]=2*pi*w[0]-pi;globe::project(*t.globe,planned.ends.lat[e],planned.ends.lon[e],over(planned.h),ex[e],ey[e],on);}
                    planned.ends.set=std::hypot(ex[1]-ex[0],ey[1]-ey[0])>1;planned.ends.angle=std::atan2(ey[1]-ey[0],ex[1]-ex[0]);}
                out.units.push_back(std::move(planned));}
            continue;}
        TextLook look;std::shared_ptr<const Word> lowerRun,upperRun;const Word* run=nullptr;
        if(ready.looks){look=(*ready.looks)[row];look.height+=((*ready.looks)[std::min(23,row+1)].height-look.height)*rowPart;
            if(job.hidePlace.id&&ready.muted&&((*ready.muted)[row].fill>>24)){look.fill=(*ready.muted)[row].fill;look.halo=(*ready.muted)[row].halo;}   // a place is open: the other names step back
            const int lower=source.isShield?12:std::clamp(int(std::floor(look.height)),7,23);
            if(look.height>0&&(look.fill>>24))for(const auto& v:ready.variants)if(v.font==look.font&&v.stretch==look.stretch){
                if(v.trackingBucket==lower)lowerRun=v.word;
                if(v.trackingBucket==lower+1)upperRun=v.word;}
            run=lowerRun.get();
            // Purpose: interpolate only compatible neighbouring optical shapes, on actual layout changes.
            // Contract: glyph/font identities must agree; a ligature change selects a complete platform run.
            // No JNI, raster or fade-only buffer rebuild. Verification: Actions tracking and real tour.
            if(run&&upperRun&&!source.isShield){
                const float fraction=std::clamp(look.height-float(lower),0.f,1.f);
                bool compatible=run->lines==upperRun->lines&&run->glyphs.size()==upperRun->glyphs.size()&&run->cuts.size()==upperRun->cuts.size();
                if(compatible)for(std::size_t g=0;g<run->glyphs.size();++g)
                    if(run->glyphs[g].font!=upperRun->glyphs[g].font||run->glyphs[g].id!=upperRun->glyphs[g].id){compatible=false;break;}
                if(compatible&&fraction>0){
                    auto mix=[&](float a,float b){return a+(b-a)*fraction;};
                    tracked.stretch=run->stretch;tracked.lines=run->lines;tracked.advance=mix(run->advance,upperRun->advance);
                    tracked.lineHeight=mix(run->lineHeight,upperRun->lineHeight);tracked.baseline=mix(run->baseline,upperRun->baseline);
                    tracked.cuts.reserve(run->cuts.size());for(std::size_t c=0;c<run->cuts.size();++c)tracked.cuts.push_back(mix(run->cuts[c],upperRun->cuts[c]));
                    tracked.glyphs.reserve(run->glyphs.size());for(std::size_t g=0;g<run->glyphs.size();++g){const auto& a=run->glyphs[g];const auto& b=upperRun->glyphs[g];tracked.glyphs.push_back({a.font,a.id,mix(a.x,b.x),mix(a.y,b.y)});}
                    run=&tracked;
                }else if(!compatible&&fraction>=.5f)run=upperRun.get();
            }}
        const Word* artwork=ready.artwork.get();if(!run&&!artwork)continue;
        const Word* const town=!artwork&&source.point&&ready.ranks?(job.hidePlace.id&&ready.ranks->greyDot[zoom]?ready.ranks->greyDot:ready.ranks->dot)[zoom].get():nullptr;if(town)artwork=town;   // the dot of a town, under its name's rules
        if(source.sign&&ready.signs.empty())continue;
        float anchorX=path[0][0],anchorY=path[0][1];
        const float art=density;   // pixels per point of the drawing and what is written on it
        const SignPlan* sign=nullptr;
        if(source.isShield){const auto& labels=t.style->labels;const auto same=[&](std::size_t i){return labels[i].isShield&&labels[i].path.start==source.path.start&&labels[i].path.count==source.path.count;};
            std::size_t first=candidate.index,last=candidate.index+1;while(first&&same(first-1))--first;while(last<labels.size()&&same(last))++last;
            const auto [made,fresh]=signPlans.try_emplace({candidate.tile,first});SignPlan& plan=made->second;
            if(fresh){plan.first=first;std::string all;std::vector<const Word*> art1;bool shown=false;float wide=0;std::size_t many=0;
                for(std::size_t i=first;i<last;++i){const Word* w=t.text->labels[i].artwork.get();art1.push_back(w);if(!w)continue;
                    const std::string one=std::to_string(labels[i].shield)+"="+labels[i].text;all+=one+"\n";shown=shown||signsShown.count(one);wide+=w->width/w->raster*art;++many;}
                wide+=kSignGap*density*float(many?many-1:0);
                float length=0;for(std::size_t i=1;i<path.size();++i)length+=std::hypot(path[i][0]-path[i-1][0],path[i][1]-path[i-1][1]);
                const auto known=signKeeps_.find(all);const RoadKeep* was=known==signKeeps_.end()||known->second.layout==layoutCount_?nullptr:&known->second;
                if(many&&!shown&&length>=wide){
                    roadSpots(length/density,wide/density,kNameRepeat,kNameEdge,spots);
                    bool keeps=false;
                    if(was){const auto spot=nearestOnRoad(path,was->px,was->py);if(spot.away<=12*density){keeps=true;spots.insert(spots.begin(),std::clamp(spot.fraction,wide/2/length,1-wide/2/length));}}
                    for(std::size_t s=0;s<spots.size()&&plan.at.empty();++s){float along=spots[s]*length-wide/2;if(along<-.5f||along+wide>length+.5f)continue;
                        std::vector<std::array<float,2>> at;std::vector<std::array<float,4>> boxes;bool free=true;
                        for(const Word* w:art1){if(!w){at.push_back({});continue;}
                            const float ww=w->width/w->raster*art,hh=w->height/w->raster*art;const auto p=pointOnRoad(path,std::clamp((along+ww/2)/length,0.f,1.f));along+=ww+kSignGap*density;
                            const std::array<float,4> box={p[0]-ww/2,p[1]-hh/2,p[0]+ww/2,p[1]+hh/2};
                            if(p[0]<t.clip[0]||p[1]<t.clip[1]||p[0]>=t.clip[2]||p[1]>=t.clip[3]||collision.overlaps(box)){free=false;break;}
                            at.push_back(p);boxes.push_back(box);}
                        if(!free)continue;
                        for(const auto& box:boxes)collision.admit(box);
                        plan.at=std::move(at);plan.stays=keeps&&s==0;
                        plan.identity=plan.stays?was->identity:"signs:"+all+"#"+std::to_string(layoutCount_);
                        const auto middle=pointOnRoad(path,spots[s]);std::array<double,3> ground{};float best=-1;   // the spot on the ground
                        for(std::size_t i=1;i<path.size();++i){const float dx=path[i][0]-path[i-1][0],dy=path[i][1]-path[i-1][1],len=dx*dx+dy*dy;
                            const float f=len>0?std::clamp(((middle[0]-path[i-1][0])*dx+(middle[1]-path[i-1][1])*dy)/len,0.f,1.f):0,away=std::hypot(path[i-1][0]+dx*f-middle[0],path[i-1][1]+dy*f-middle[1]);
                            if(best>=0&&away>=best)continue;
                            best=away;const auto a=t.style->labelPoints[source.path.start+i-1],b=t.style->labelPoints[source.path.start+i];
                            const auto w=worldOf(t,a.x+(double(b.x)-a.x)*f,a.y+(double(b.y)-a.y)*f);ground={w[0],w[1],roadH(a)};}
                        RoadKeep next;next.x=plan.stays?was->x:ground[0];next.y=plan.stays?was->y:ground[1];next.h=ground[2];next.identity=plan.identity;next.layout=layoutCount_;next.px=middle[0];next.py=middle[1];
                        signKeeps_[all]=next;
                        for(std::size_t i=first;i<last;++i)if(art1[i-first])signsShown.insert(std::to_string(labels[i].shield)+"="+labels[i].text);}
                }}
            if(plan.at.empty())continue;
            sign=&plan;anchorX=plan.at[candidate.index-plan.first][0];anchorY=plan.at[candidate.index-plan.first][1];}
        float scale=look.height*art/32;
        if(source.isShield&&artwork&&run)scale=std::min(scale,std::min(
            std::max(1.f,artwork->width*art/2-4*art)/run->advance,
            std::max(1.f,artwork->height*art/2-2*art)/run->lineHeight));
        const bool road=run&&!source.point&&!source.isShield;
        // Apple keeps PID193 points free around every name. A box that already holds the halo only gets the rest.
        const float room=run&&ready.looks?ready.looks->room[row]*density:0,pastHalo=run&&ready.looks?std::max(0.f,room-ready.looks->haloWidth[row]*density):0;
        const auto roomy=[](std::array<float,4> b,float by){return std::array<float,4>{b[0]-by,b[1]-by,b[2]+by,b[3]+by};};
        const RoadKeep* keep=nullptr;int place=0;std::array<float,2> middle{};bool slid=false;   // middle: where the middle of a street name is
        if(road){
            if(run->lines!=1)continue; // a multi-paragraph caption cannot be laid along a single road baseline
            auto& others=namePlaces[source.text];if(others.size()>=std::size_t(kNamePlaces))continue;
            // Which of the street's places this is: the nearest one that is not taken yet; none left = a new one, only while the zoom rests.
            float nearest=0;int freePlace=-1;
            for(int p=0;p<kNamePlaces;++p){const auto kept=roadKeeps_.find(roadKey(source.text,p));
                if(kept==roadKeeps_.end()){if(freePlace<0)freePlace=p;continue;}
                if(kept->second.type!=source.type||kept->second.layout==layoutCount_)continue;
                const float away=nearestOnRoad(path,kept->second.px,kept->second.py).away;
                if(!keep||away<nearest){keep=&kept->second;nearest=away;place=p;}}
            if(!keep){if(freePlace<0)continue;place=freePlace;if(!others.empty()&&!zoomRests){out.again=true;continue;}}
            const float nameWide=run->cuts.back()*scale;
            const float repeat=std::clamp(ready.looks?ready.looks->repeat[row]:kNameRepeat,10.f,std::max(10.f,(float(width)+float(height))/density*.375f));   // roadMetricsForZ 0x1b6a37994
            const auto spaced=[&](std::array<float,2> at){return std::all_of(others.begin(),others.end(),[&](const auto& o){return std::hypot(o[0]-at[0],o[1]-at[1])>=repeat*density+nameWide;});};
            bool fits=false;middle={};slid=false;
            // The place it had; when something ranked higher is there now and the zoom rests, up to one and a half names along the same street
            // (OURS: 12 points is how far two tile sets may differ in where a road lies).
            if(keep){const auto spot=nearestOnRoad(path,keep->px,keep->py);
                const float half=spot.length>0?run->cuts.back()*scale/2/spot.length+1e-4f:1,radius=run->lineHeight*scale/2;
                if(spot.away<=12*density&&half<.5f){const float kept=std::clamp(spot.fraction,half,1-half);
                    for(const int step:{0,1,-1,2,-2,3,-3}){const float at=kept+step*half;
                        const auto centre=pointOnRoad(path,at);
                        if(!zoomRests&&(step||std::hypot(centre[0]-keep->px,centre[1]-keep->py)>12*density))break;
                        if(at<half||at>1-half||!spaced(centre)||!roadLetters(path,run->cuts,scale,letters,at))continue;
                        const auto& mid=letters[letters.size()/2];
                        if(mid.x<t.clip[0]||mid.y<t.clip[1]||mid.x>=t.clip[2]||mid.y>=t.clip[3])continue;
                        std::array<float,4> box={mid.x,mid.y,mid.x,mid.y};
                        for(const auto& l:letters)box={std::min(box[0],l.x-radius),std::min(box[1],l.y-radius),std::max(box[2],l.x+radius),std::max(box[3],l.y+radius)};
                        if(collision.overlaps(roomy(box,room)))continue;
                        fits=true;middle=centre;slid=step!=0;++(step?roadsSlid_:roadsKept_);break;}
                }}
            if(!fits&&keep&&!zoomRests){out.again=true;++roadsWaited_;continue;}
            if(!fits){float length=0;for(std::size_t i=1;i<path.size();++i)length+=std::hypot(path[i][0]-path[i-1][0],path[i][1]-path[i-1][1]);
                const float radius=run->lineHeight*scale/2;roadSpots(length/density,nameWide/density,repeat,kNameEdge,spots);
                for(const float at:spots){const auto centre=pointOnRoad(path,at);
                    if(centre[0]<t.clip[0]||centre[1]<t.clip[1]||centre[0]>=t.clip[2]||centre[1]>=t.clip[3]||!spaced(centre)||!roadLetters(path,run->cuts,scale,letters,at))continue;
                    const auto& mid=letters[letters.size()/2];if(mid.x<t.clip[0]||mid.y<t.clip[1]||mid.x>=t.clip[2]||mid.y>=t.clip[3])continue;
                    std::array<float,4> box={mid.x,mid.y,mid.x,mid.y};
                    for(const auto& l:letters)box={std::min(box[0],l.x-radius),std::min(box[1],l.y-radius),std::max(box[2],l.x+radius),std::max(box[3],l.y+radius)};
                    if(collision.overlaps(roomy(box,room)))continue;
                    fits=true;middle=centre;break;}
                if(!fits)continue;}
            anchorX=letters[letters.size()/2].x;anchorY=letters[letters.size()/2].y;
        }
        if(anchorX<t.clip[0]||anchorY+lift<t.clip[1]||anchorX>=t.clip[2]||anchorY+lift>=t.clip[3])continue;
        const std::string displayIdentity=std::to_string(source.point)+":"+std::to_string(source.isShield)+":"+source.text+":"+std::to_string(source.type)+":"+std::to_string(source.shield)+
            (source.sign?":"+std::to_string(source.sign->station):std::string())+(place?":place"+std::to_string(place):std::string());   // the stations of one interchange have the same name
        if(!sign&&seen.count(displayIdentity))continue;
        // A shared word is not a label identity: two branches of the same business must not teleport one
        // retained unit between anchors. Immutable source/candidate identity survives identical reuploads.
        const std::string natural=displayIdentity+"@"+std::to_string(t.source.z)+"/"+std::to_string(t.source.x)+"/"+
            std::to_string(t.source.y)+":"+std::to_string(t.style->kind)+":"+std::to_string(t.revision)+":"+std::to_string(candidate.index);
        // The same name at the same spot in the same look goes on without a fade when the tile under it is replaced.
        // One that moves to a free spot is a new label: it fades in there while the old one fades out, never jumps.
        if(source.point)if(const auto kept=pointKeeps_.find(displayIdentity);kept!=pointKeeps_.end()&&kept->second.layout!=layoutCount_)keep=&kept->second;
        const float moved=!keep?0:road?std::hypot(middle[0]-keep->px,middle[1]-keep->py):std::hypot(anchorX-keep->px,anchorY-keep->py);
        const bool goesOn=keep&&!slid&&(keep->natural==natural?moved<=12*density:keep->fill==look.fill&&keep->halo==look.halo&&moved<=(source.point?3.f:1.5f)*density);
        const std::string identity=sign?sign->identity+":"+std::to_string(candidate.index-sign->first):goesOn?keep->identity:road?natural+"#"+std::to_string(layoutCount_):natural;
        bool pending=false,drawing=false;
        if(artwork){const float s=art/artwork->raster;quads.push_back(rect(anchorX-artwork->width*s/2,anchorY-artwork->height*s/2,artwork->width*s,artwork->height*s,artwork,.5f));}
        if(run){const int bucket=glyphBucket(scale*32);const float pixelScale=scale*32/bucket;
            float originX=anchorX-run->advance*scale/2;
            float baselineY=anchorY+(run->baseline-run->lineHeight*.5f)*scale;
            if(source.isShield){originX+=ready.captionOffset[0]*art;
                if(ready.captionOffset[1]>0&&artwork){const float half=artwork->height*art/(2*artwork->raster);
                    baselineY=anchorY+std::clamp(ready.captionOffset[1]*art-half,-half+run->baseline*scale,half-(run->lineHeight-run->baseline)*scale);}}
            // A station sign with its name beside it and the badges of its lines under the name (iOS TransitNodeLabelFeature). Measured on a
            // simulator picture (evidence-transit simrc-9012): name 3 points from the sign's edge, badges 2 apart, 2.75 under the name; the row
            // starts at the end of the name that is next to the sign, and the name alone is level with the sign.
            else if(source.sign){
                const auto wide=[&](const Word& w){return w.advance/2*density;};const auto high=[&](const Word& w){return (w.lineHeight>0?w.lineHeight:w.advance)/2*density;};
                const float between=2*density;
                float signW=-between,signH=0,rim=0,rowW=-between,rowH=0;
                for(const auto& w:ready.signs){signW+=wide(*w)+between;signH=std::max(signH,high(*w));rim=std::max(rim,std::min(2*density,(w->width/w->raster*density-wide(*w))/2));}
                for(const auto& w:ready.row){rowW+=wide(*w)+between;rowH=std::max(rowH,high(*w));}
                const float gap=3*density+rim,textW=run->advance*scale,textH=run->lineHeight*scale,halo=(ready.looks?ready.looks->haloWidth[row]:0)*density;
                const bool under=ready.ranks&&(ready.ranks->allowed[zoom]&0x40)&&!(ready.ranks->allowed[zoom]&0x8000);
                bool placed=false;float rowX=0,rowY=0;
                for(const int spot:{0,4,6}){if(spot==6&&!under)continue;   // PID 224 = 0x11: right or left of the sign; PID 225 bit 6: below it too
                    originX=spot==0?anchorX+signW/2+gap:spot==4?anchorX-signW/2-gap-textW:anchorX-textW/2;
                    const float top=spot==6?anchorY+signH/2+gap:anchorY-textH/2;
                    baselineY=top+run->baseline*scale;
                    rowX=spot==0?originX:spot==4?originX+textW-rowW:anchorX-rowW/2;rowY=top+textH+2.75f*density;
                    std::array<float,4> all={std::min(anchorX-signW/2-rim,originX-halo),std::min(anchorY-signH/2-rim,top-halo),
                        std::max(anchorX+signW/2+rim,originX+textW+halo),std::max(anchorY+signH/2+rim,top+textH+halo)};
                    if(!ready.row.empty()){all[0]=std::min(all[0],rowX);all[2]=std::max(all[2],rowX+rowW);all[3]=std::max(all[3],rowY+rowH);}
                    if(!collision.overlaps(roomy(all,pastHalo))){placed=true;if(spot)++out.alternates;break;}
                }
                if(!placed)continue;
                const auto put=[&](const Word& w,float centreX,float centreY){const float s=density/w.raster;
                    quads.push_back(rect(centreX-w.width*s/2,centreY-w.height*s/2,w.width*s,w.height*s,&w,.5f));};
                float x=anchorX-signW/2;for(const auto& w:ready.signs){put(*w,x+wide(*w)/2,anchorY);x+=wide(*w)+between;}
                x=rowX;for(std::size_t b=0;b<ready.row.size();++b){const auto& w=ready.row[b];put(*w,x+wide(*w)/2,rowY+rowH/2);
                    if(b<ready.rowOf.size()&&ready.rowOf[b]<source.sign->row.size())
                        badgeBoxes.push_back({{x-anchorX,rowY-anchorY,x+wide(*w)-anchorX,rowY+rowH-anchorY},source.sign->row[ready.rowOf[b]].lines});
                    x+=wide(*w)+between;}
            }
            // Purpose: place POI names beside the visible badge rather than outside its transparent shadow crop.
            // Invocation: non-shield artwork caption layout; CoreArtwork.measure supplies advance=visible diameter at2x.
            // Contract: convert that diameter to a screen radius once, retaining the existing3-point gap and full image.
            // Visual: names sit close to their icons; shield captions and text-only anchors keep their own placement.
            // Verification: actual365-row asset metrics and source parse checks; phone pixels require the next build.
            // Owner 2026-12-21 "D" / "Do now": iOS alternate caption spots. CaptionedIconLabelPart::tryAlternatePlacements
            // 0x1b68a2120 tries the style's default spot (PID224) then the allowed ones (PID225) in
            // horizontalPositionsInPreferredOrder (caption_policy.hpp, initAlternatePlacements 0x1b69493a4) and keeps the
            // first that LabelCollider accepts; ours dropped the name when the right-hand spot was taken.
            // Spot geometry = iconLabelAnchors 0x1b772fc58 (icon edge per spot, read from the binary) + text side from
            // textOriginOffsetForPosition 0x1b67bda88: 0 right, 1 up-right, 2 above, 3 up-left, 4 left, 5 down-left,
            // 6 below, 7 down-right, 8 on the icon (VectorKit y is up: its +y edge "8" with bottomAlignInset = our top).
            // Room per side from the style (TextLooks::margin); 3 points to an icon, 1 to a dot where the style says nothing (OURS).
            else if(artwork||source.dotPoints>0){   // station names: beside the dot, which is drawn as a pin (core.cpp)
                constexpr std::array<std::array<std::uint8_t,2>,9> iconAnchors={{{2,3},{2,8},{3,8},{1,8},{1,3},{1,5},{3,5},{2,5},{3,3}}};
                const float radius=artwork?artwork->advance*density/4:source.dotPoints*density,gap=town?ready.ranks->dotGap[zoom]*density:artwork?3*density:1*density,textWidth=run->advance*scale;
                const float ascent=run->baseline*scale,descent=(run->lineHeight*float(std::max(1u,run->lines))-run->baseline)*scale;
                std::array<std::uint8_t,10> spots{};std::size_t spotCount=0;
                const std::uint8_t primary=ready.ranks?ready.ranks->position[zoom]:9;
                if(!artwork){   // PID 224 = 0x11 on stations: right or left of the dot; PID 225 bit 6: below it as well
                    spots[spotCount++]=0;spots[spotCount++]=4;if(ready.ranks&&(ready.ranks->allowed[zoom]&0x40)&&!(ready.ranks->allowed[zoom]&0x8000))spots[spotCount++]=6;
                }else if(primary>8)spots[spotCount++]=0;   // no PID224 default: the former right-of-icon spot only
                else{spots[spotCount++]=primary;
                    CaptionPolicy policy;policy.hasIcon=true;policy.current={1,1,primary};policy.primaryPosition=primary;
                    policy.allowed=ready.ranks->allowed[zoom];
                    const auto alternates=captionAlternates(policy);
                    for(std::size_t a=0;a<alternates.count&&spotCount<spots.size();++a)spots[spotCount++]=alternates.values[a].position;}
                bool placed=false;
                for(std::size_t s=0;s<spotCount&&!placed;++s){const auto& anchor=iconAnchors[std::min<std::size_t>(spots[s],8)];
                    const bool corner=anchor[0]!=3&&anchor[1]!=3;
                    const auto side=[&](int k){const float m=ready.looks&&!town?ready.looks->margin[row][k]:-1;return m>=0?m*density:gap;};
                    const float beside=side(corner?4:anchor[0]==1?1:0),level=side(corner?5:anchor[1]==8?2:3);
                    originX=anchor[0]==1?anchorX-radius-beside-textWidth:anchor[0]==2?anchorX+radius+beside:anchorX-textWidth/2;
                    baselineY=anchor[1]==8?anchorY-radius-level-descent:anchor[1]==5?anchorY+radius+level+ascent:
                        anchorY+(run->baseline-run->lineHeight*.5f)*scale;
                    if(!collision.overlaps(roomy({originX,baselineY-ascent,originX+textWidth,baselineY+descent},room))){placed=true;if(s)++out.alternates;}
                }
                if(!placed)continue;
            }
            // Metadata bounds reject blocked runs before asking for bitmap work; actual ink+halo bounds
            // still own final admission below. Transparent SDF padding is never collision geometry.
            std::array<float,4> rough={originX,baselineY-run->baseline*scale,
                originX+run->advance*scale,baselineY+(run->lineHeight-run->baseline)*scale};
            if(!letters.empty()){rough={anchorX,anchorY,anchorX,anchorY};const float radius=run->lineHeight*scale/2;
                for(const auto& l:letters){rough[0]=std::min(rough[0],l.x-radius);rough[1]=std::min(rough[1],l.y-radius);
                    rough[2]=std::max(rough[2],l.x+radius);rough[3]=std::max(rough[3],l.y+radius);}}
            if(!sign&&collision.overlaps(roomy(rough,pastHalo)))continue;   // the signs of a road have their room already
            const float haloPoints=ready.looks?ready.looks->haloWidth[row]:0;
            const float edge=std::max(1.f/255.f,.5f-(haloPoints*density/pixelScale)/(2*std::max(1,glyphPadding())));
            const bool shaded=source.point&&!source.isShield&&ready.looks&&ready.looks->shadowAt[row][2]>0&&!(job.hidePlace.id&&ready.muted);
            for(const auto& glyph:run->glyphs){const auto key=glyphKey(*run,glyph,bucket);
                auto cell=useGlyph(key,*run,glyph,bucket);
                if(!cell||cell->state.load(std::memory_order_acquire)==0){++out.pending;pending=drawing=true;continue;}
                if(cell->state.load(std::memory_order_acquire)!=1){pending=true;continue;}
                held.push_back(cell);const auto& image=cell->image;
                if(shaded){const float at=baselineY+(glyph.y-run->baseline)*scale,left=originX+glyph.x*scale,right=left+(image.left+image.width-glyphPadding())*pixelScale;
                    auto line=std::find_if(shadeLines.begin(),shadeLines.end(),[&](const auto& l){return std::abs(l[1]-at)<.5f;});
                    if(line==shadeLines.end())shadeLines.push_back({left,at,std::max(left,right)});
                    else {(*line)[0]=std::min((*line)[0],left);(*line)[2]=std::max((*line)[2],right);}}
                if(letters.empty())quads.push_back(rect(originX+glyph.x*scale+image.left*pixelScale,
                    baselineY+glyph.y*scale+image.top*pixelScale,image.width*pixelScale,image.height*pixelScale,&image,edge));
                else{const auto upper=std::upper_bound(run->cuts.begin(),run->cuts.end(),glyph.x);
                    const auto i=std::min(letters.size()-1,std::size_t(std::max<std::ptrdiff_t>(0,upper-run->cuts.begin()-1)));
                    const float mid=(run->cuts[i]+run->cuts[i+1])/2;
                    const float left=(glyph.x-mid)*scale+image.left*pixelScale;
                    const float top=(run->baseline-.5f*run->lineHeight+glyph.y)*scale+image.top*pixelScale;
                    float xs[]={left,left+image.width*pixelScale,left+image.width*pixelScale,left};
                    float ys[]={top,top,top+image.height*pixelScale,top+image.height*pixelScale};
                    Quad q{{},{},0,float(image.width),0,float(image.height),&image,edge};
                    for(int j=0;j<4;++j){q.x[j]=letters[i].x+letters[i].tx*xs[j]-letters[i].ty*ys[j];q.y[j]=letters[i].y+letters[i].ty*xs[j]+letters[i].tx*ys[j];}quads.push_back(q);
                }
            }
        }
        // Its letters are being drawn for a new size: it keeps its room, and stays as it is when it is already shown. Before, it was left out, faded,
        // and a lower ranked name took its place for a moment.
        if(pending&&drawing&&run&&!letters.empty()){const float radius=run->lineHeight*scale/2;std::array<float,4> box={anchorX,anchorY,anchorX,anchorY};
            for(const auto& l:letters)box={std::min(box[0],l.x-radius),std::min(box[1],l.y-radius),std::max(box[2],l.x+radius),std::max(box[3],l.y+radius)};
            if(collision.admit(roomy(box,room))){const bool stays=keep&&!slid&&moved<=12*density;PlannedUnit wait;wait.identity=stays?keep->identity:identity;wait.hold=true;
                out.units.push_back(std::move(wait));seen.insert(displayIdentity);++labelsHeld_;namePlaces[source.text].push_back(middle);
                if(stays)roadKeeps_[roadKey(source.text,place)].layout=layoutCount_;}
            continue;}
        if(pending&&drawing&&sign&&sign->stays){PlannedUnit wait;wait.identity=identity;wait.hold=true;out.units.push_back(std::move(wait));++labelsHeld_;continue;}
        if(pending&&drawing&&goesOn){PlannedUnit wait;wait.identity=identity;wait.hold=true;out.units.push_back(std::move(wait));seen.insert(displayIdentity);++labelsHeld_;
            pointKeeps_[displayIdentity].layout=layoutCount_;continue;}
        if(pending||quads.empty()||plannedQuads+quads.size()>4096)continue;
        std::array<float,4> bounds={std::numeric_limits<float>::max(),std::numeric_limits<float>::max(),-std::numeric_limits<float>::max(),-std::numeric_limits<float>::max()};
        for(const auto& q:quads){
            const bool glyph=q.image->key.rfind("glyph:",0)==0;
            const float margin=glyph?std::max(0.f,float(glyphPadding())-(ready.looks?ready.looks->haloWidth[row]:0)*density/(scale*32/glyphBucket(scale*32))):0;
            const float u0=std::max(q.u0,margin),u1=std::min(q.u1,float(q.image->width)-margin);
            const float v0=std::max(q.v0,margin),v1=std::min(q.v1,float(q.image->height)-margin);
            if(u1<=u0||v1<=v0)continue;
            for(int j=0;j<4;++j){const float u=((j==1||j==2?u1:u0)-q.u0)/(q.u1-q.u0),v=((j>=2?v1:v0)-q.v0)/(q.v1-q.v0);
                const float x=q.x[0]+u*(q.x[1]-q.x[0])+v*(q.x[3]-q.x[0]),y=q.y[0]+u*(q.y[1]-q.y[0])+v*(q.y[3]-q.y[0]);
                bounds[0]=std::min(bounds[0],x);bounds[1]=std::min(bounds[1],y);bounds[2]=std::max(bounds[2],x);bounds[3]=std::max(bounds[3],y);}}
        if(bounds[0]>bounds[2]||bounds[1]>bounds[3])continue;
        if(!sign&&!collision.admit(roomy(bounds,pastHalo)))continue;
        if(row!=zoom)++rowsBorrowed_;
        PlannedUnit planned;planned.identity=identity;planned.kind=source.isShield?3:placeNames(t.style->kind)?2:source.point?1:0;
        planned.fill=look.fill;planned.halo=look.halo;planned.family=t.family;planned.revision=t.revision;planned.opacity=t.opacity;
        planned.anchorX=anchorX;planned.anchorY=anchorY;planned.globe=t.globe!=nullptr;
        if(planned.globe){planned.lat=firstLat;planned.lon=firstLon;planned.h=raisedRoad?roadH(t.style->labelPoints[source.path.start]):groundH;planned.offX=anchorX-path[0][0];planned.offY=anchorY-path[0][1];}
        // Names and signs along a road: their own spot on the line, not its start (they slid off the street while zooming, owner 2026-12-24).
        if(!source.point){
            const auto ground=[&](float x,float y){float best=-1;std::array<double,3> out{};
                for(std::size_t i=1;i<path.size();++i){const float dx=path[i][0]-path[i-1][0],dy=path[i][1]-path[i-1][1],len=dx*dx+dy*dy;
                    const float f=len>0?std::clamp(((x-path[i-1][0])*dx+(y-path[i-1][1])*dy)/len,0.f,1.f):0,away=std::hypot(path[i-1][0]+dx*f-x,path[i-1][1]+dy*f-y);
                    if(best>=0&&away>=best)continue;
                    best=away;const auto a=t.style->labelPoints[source.path.start+i-1],b=t.style->labelPoints[source.path.start+i];
                    const double qx=a.x+(double(b.x)-a.x)*f,qy=a.y+(double(b.y)-a.y)*f;const auto w=worldOf(t,qx,qy);
                    out={w[0],w[1],roadH({std::int16_t(std::lround(qx)),std::int16_t(std::lround(qy))})};}
                return out;};
            const auto at=ground(anchorX,anchorY);
            if(planned.globe&&path.size()>1){float px=0,py=0;bool on=false;
                planned.lat=latOf(at[1]);planned.lon=2*pi*at[0]-pi;planned.h=at[2];
                globe::project(*t.globe,planned.lat,planned.lon,over(planned.h),px,py,on);planned.offX=anchorX-px;planned.offY=anchorY-py;
                if(road&&letters.size()>1){float ex[2],ey[2];
                    for(int e=0;e<2;++e){const auto& l=e?letters.back():letters.front();const auto w=ground(l.x,l.y);
                        planned.ends.lat[e]=latOf(w[1]);planned.ends.lon[e]=2*pi*w[0]-pi;globe::project(*t.globe,planned.ends.lat[e],planned.ends.lon[e],over(planned.h),ex[e],ey[e],on);}
                    planned.ends.set=std::hypot(ex[1]-ex[0],ey[1]-ey[0])>1;planned.ends.angle=std::atan2(ey[1]-ey[0],ex[1]-ex[0]);}}
            // A name that stayed keeps the very same ground point: taking it from the picture again adds a little error at every layout.
            if(road&&path.size()>1){const auto spot=goesOn?std::array<double,3>{keep->x,keep->y,keep->h}:ground(middle[0],middle[1]);
                roadKeeps_[roadKey(source.text,place)]={spot[0],spot[1],planned.identity,natural,source.type,look.fill,look.halo,layoutCount_,middle[0],middle[1],spot[2]};
                namePlaces[source.text].push_back(middle);}
        }else if(!source.isShield){const auto p=t.style->labelPoints[source.path.start];const auto w=worldOf(t,p.x,p.y);
            pointKeeps_[displayIdentity]={w[0],w[1],planned.identity,natural,source.type,look.fill,look.halo,layoutCount_,anchorX,anchorY,groundH};}
        if(planned.kind==2||source.place){planned.name=source.text;planned.place=source.place;   // these answer a tap
            planned.box={bounds[0]-anchorX,bounds[1]-anchorY,bounds[2]-anchorX,bounds[3]-anchorY};}
        planned.badges=badgeBoxes;
        // The soft shadow behind every line of a place's name: a box 10 % smaller than the line (0x1b67dfd88), blurred, a little lower. Under everything else.
        if(!shadeLines.empty()){const auto& s=ready.looks->shadowAt[row];const float blur=s[2]*density,high=run->lineHeight*scale;
            for(const auto& l:shadeLines){const float wide=l[2]-l[0],hx=wide/2-std::min(high*.1f,wide/2)+blur,hy=high*.4f+blur,cx=(l[0]+l[2])/2+s[0]*density,cy=l[1]+high/2+s[1]*density;
                Quad q{{cx-hx,cx+hx,cx+hx,cx-hx},{cy-hy,cy-hy,cy+hy,cy+hy},0,0,0,0,quads.back().image,blur,{hx,hy},ready.looks->shadow[row]};
                planned.quads.push_back(q);}}
        plannedQuads+=planned.quads.size();
        planned.quads.insert(planned.quads.end(),quads.begin(),quads.end());planned.text=t.text;
        out.held.insert(out.held.end(),held.begin(),held.end());plannedQuads+=quads.size();
        seen.insert(displayIdentity);
        // Purpose: expose the final point->pixel boundary by class through the existing auto-uploader.
        // Invocation: admitted label/new look, bounded by finite style/type/zoom identities. Contract: no
        // density in32px shaping; physical em height = source points*density exactly once. CI compares
        // these actual submitted colours/heights against the iOS reference with explicit tolerances.
        const unsigned labelClass=source.isShield?3:placeNames(t.style->kind)?2:source.point?1:0;
        if(run&&appearanceReceipts_.size()<2048&&appearanceReceipts_.insert({labelClass,unsigned(ready.resolvedStyle),unsigned(zoom),source.type}).second)
            diag::log("label look class=%s type=%u style=%d z=%d pt=%.3f density=%.3f px=%.3f fill=%08x halo=%08x haloPt=%.3f font=%d width=%.3f iconPt=%.3f iconPx=%.3f trackingBucket=%d",
                labelClass==3?"shield":labelClass==2?"poi":labelClass==1?"place":"road",source.type,ready.resolvedStyle,zoom,look.height,density,
                scale*32,look.fill,look.halo,ready.looks?ready.looks->haloWidth[zoom]:0,look.font,look.stretch,artwork?artwork->advance/2:0,artwork?artwork->advance*density/2:0,source.isShield?12:std::clamp(int(std::floor(look.height)),7,23));
        out.units.push_back(std::move(planned));
    }
    if(layoutCount_%240==0){diag::log("street names in 240 layouts: kept=%zu slid=%zu waited=%zu known=%zu, labels held for letters=%zu, with the text of the step before=%zu",roadsKept_,roadsSlid_,roadsWaited_,roadKeeps_.size(),labelsHeld_,rowsBorrowed_);
        roadsKept_=roadsSlid_=roadsWaited_=labelsHeld_=rowsBorrowed_=0;}
}
// Item 7: render-thread commit of a worker layout. Same admission as the former single-thread pass: atlas upload,
// free-slot check, unit create/refresh with the layout camera, then units the layout did not place fade out.
bool VkLabels::commit(VkCommandBuffer cmd,unsigned slot,std::uint64_t frame,LayoutResult& result,FrameClock& clock,FadeTotals& totals,Stats& stats,std::string& error){
    const float cameraZoom=float(camera_.zoom+camera_.zoomShift);
    const float width=float(result.camera.widthPx),height=float(result.camera.heightPx);
    auto vertex=[&](float x,float y,float u,float v){
        return Vertex{std::int16_t(std::lround(std::clamp(x/width-.5f,-1.f,1.f)*32767)),std::int16_t(std::lround(std::clamp(y/height-.5f,-1.f,1.f)*32767)),
            std::uint16_t(std::lround(u/1024*65535)),std::uint16_t(std::lround(v/1024*65535))};};
    freeSlots_.reset([&](unsigned index){return quads_[index].used;});
    ++layouts_;
    for(auto& [key,unit]:units_)unit.wanted=false;
    stats.pending+=result.pending;stats.alternates+=result.alternates;stats.layoutWorkerMs=result.ms;
    std::vector<Region> regions;
    if(result.again)stats.retry=true;
    const auto stay=[&](const std::string& identity){if(const auto shown=units_.find(identity);shown!=units_.end()){shown->second.wanted=true;shown->second.fade.target(true,cameraZoom,clock.now,totals);}};
    for(const auto& planned:result.units){regions.clear();
        if(planned.hold){stay(planned.identity);continue;}
        const auto beforeBytes=stats.uploadedBytes;bool uploaded=true;
        for(const auto& q:planned.quads){Region region{};
            if(!upload(cmd,slot,frame,*q.image,region,stats,error)){if(!error.empty())return false;uploaded=false;break;}regions.push_back(region);}
        if(!uploaded){stay(planned.identity);continue;}
        auto found=units_.find(planned.identity);
        if(freeSlots_.size()+(found==units_.end()?0:found->second.quads.size())<planned.quads.size()){if(fading())stats.retry=true;continue;}
        auto [unitIt,created]=units_.try_emplace(planned.identity);auto& unit=unitIt->second;
        if(created){++totals.shows;unit.fade.started=clock.now;unit.fade.advance(0,cameraZoom,totals);
            unit.family=planned.family;unit.revision=planned.revision;unit.tileAlpha=planned.opacity;unit.inheritTile=planned.opacity<1;}
        else {unit.fade.target(true,cameraZoom,clock.now,totals);
            if(unit.inheritTile){unit.family=planned.family;unit.revision=planned.revision;unit.tileAlpha=std::max(unit.tileAlpha,planned.opacity);if(unit.tileAlpha>=1)unit.inheritTile=false;}}
        unit.wanted=true;unit.camera=result.camera;unit.anchorX=planned.anchorX;unit.anchorY=planned.anchorY;unit.images.clear();
        unit.globe=planned.globe;
        if(unit.globe){unit.lat=planned.lat;unit.lon=planned.lon;unit.h=planned.h;unit.offX=planned.offX;unit.offY=planned.offY;}
        unit.kind=planned.kind;unit.name=planned.name;unit.place=planned.place;unit.box=planned.box;unit.ends=planned.ends;unit.badges=planned.badges;
        while(unit.quads.size()>planned.quads.size()){const auto i=unit.quads.back();quads_[i].used=false;freeSlots_.release(i);unit.quads.pop_back();}
        while(unit.quads.size()<planned.quads.size()){const auto i=freeSlots_.take();quads_[i].used=true;quads_[i].dirty=3;unit.quads.push_back(i);}
        for(std::size_t i=0;i<planned.quads.size();++i){const auto& q=planned.quads[i];const auto& r=regions[i];const auto index=unit.quads[i];auto& dest=quads_[index];
            std::array<Vertex,4> packed{};for(int j=0;j<4;++j)packed[j]=q.box[0]>0?vertex(q.x[j],q.y[j],j==1||j==2?1024.f:0.f,j>=2?1024.f:0.f):vertex(q.x[j],q.y[j],r.x+(j==1||j==2?q.u1:q.u0),r.y+(j>=2?q.v1:q.v0));
            if(std::memcmp(dest.vertices.data(),packed.data(),sizeof(packed))){dest.vertices=packed;dest.dirty=3;}
            // New/reused slots must update both fenced buffers even when their bytes equal a previous owner.
            if(created)dest.dirty=3;
            dest.batch={index*6,6,r.page,planned.fill,q.box[0]>0?q.tint:planned.halo,q.box[0]<=0&&q.image->channels==4,q.edge,{q.box[0],q.box[1]}};
            unit.images.push_back(q.image->key);}
        auto receipt=std::find_if(receipts_.begin(),receipts_.end(),[&](const auto& x){return x.text==planned.text;});
        if(receipt==receipts_.end())receipts_.push_back({planned.text,stats.uploadedBytes-beforeBytes});else receipt->bytes+=stats.uploadedBytes-beforeBytes;
    }
    for(auto it=units_.begin();it!=units_.end();){auto& unit=it->second;
        if(!unit.wanted){unit.fade.target(false,float(unit.camera.zoom+unit.camera.zoomShift),clock.now,totals);unit.fade.advance(0,cameraZoom,totals);}
        if(unit.fade.state==LabelFade::State::Hidden){for(auto q:unit.quads)quads_[q].used=false;it=units_.erase(it);}else ++it;
    }
    return true;
}
// Item 7: one worker; the newest job replaces a queued one; results of a trimmed/older generation are dropped.
void VkLabels::layoutLoop(){
    for(;;){std::unique_ptr<LayoutJob> job;
        {std::unique_lock<std::mutex> lock(layoutMutex_);layoutWake_.wait(lock,[&]{return layoutStop_||nextJob_!=nullptr;});
            if(layoutStop_)return;job=std::move(nextJob_);layoutBusy_=true;}
        auto result=std::make_unique<LayoutResult>();const auto start=std::chrono::steady_clock::now();
        try{layout(*job,*result);}catch(const std::exception& failure){diag::log("label layout failed: %s",failure.what());result->units.clear();}
        result->ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        {std::lock_guard<std::mutex> lock(layoutMutex_);layoutBusy_=false;if(job->generation==layoutGeneration_)doneLayout_=std::move(result);}
    }
}
// Purpose: submit retained quads with one premultiplied alpha per label unit.
// Invocation: after geometry, same frame clock. Contract: no allocation or vertex rewrite; hidden labels
// retain their ground-camera position under pan/pitch/surface rotation. Adjacent equal-material quads share
// one indexed draw, including across units only when all push constants and material state agree exactly.
// No reordering, buffer rewrite or merging across unequal alpha/camera boundaries. Zero combined alpha has no colour/depth
// effect in this depth-disabled pass and submits nothing. Verification: range equivalence/fade/tour image gates.
// Terrain-on step 3 (see setElevation): label point -> Mercator X/Y -> finest elevation tile containing it -> bilinear
// metres (iOS sampler 2) -> logical px = metres * G * sin(pitch) * px per metre at that latitude (map.vert's scale).
float VkLabels::groundLiftPx(const Tile& t,LabelPoint p,const LayoutJob& job)const{
    const double pi=3.14159265358979323846,n=std::ldexp(1.0,t.source.z);
    const double v=p.y/32767.0*t.quant[1]+t.quant[3],Y=(t.source.y+1-v)/n;
    const double pxPerMetre=job.camera.pixelsPerWorld()*std::cosh(pi*(1-2*Y))/40075016.686;
    return float(groundMetres(t,p,job.elevation)*job.elevationLift*pxPerMetre);
}
// Ground metres under a label point (finest elevation raster containing it, bilinear); 0 without a raster. Shared by the
// flat 3D-switch view (groundLiftPx) and the 3D-button view (globe::project height).
float VkLabels::groundMetres(const Tile& t,LabelPoint p,const std::vector<Elevation>& elevation,float none)const{
    const double n=std::ldexp(1.0,t.source.z);
    const double u=p.x/32767.0*t.quant[0]+t.quant[2],v=p.y/32767.0*t.quant[1]+t.quant[3];
    const double X=(t.source.x+u)/n,Y=(t.source.y+1-v)/n;
    const ElevationRaster* best=nullptr;int bestZ=-1;float bu=0,bv=0;
    for(const auto& e:elevation){if(!e.raster||e.key.z<=bestZ)continue;
        const double m=std::ldexp(1.0,e.key.z),lu=X*m-e.key.x,lv=e.key.y+1-Y*m;
        if(lu<0||lu>1||lv<0||lv>1)continue;
        best=e.raster.get();bestZ=e.key.z;bu=float(lu);bv=float(lv);}
    float metres=0;
    if(!best||!best->metresAt(bu,bv,metres))return none;
    return metres;
}
std::vector<LabelTap> VkLabels::taps()const{
    constexpr double pi=3.14159265358979323846;
    std::vector<LabelTap> out;
    for(const auto& [key,unit]:units_){if(!unit.wanted||(unit.kind!=2&&!unit.place)||unit.camera.widthPx<=0)continue;
        LabelTap t;t.box=unit.box;t.name=unit.name;t.place=unit.place;t.badges=unit.badges;
        if(unit.globe){t.lat=unit.lat*180/pi;t.lon=unit.lon*180/pi;}
        else{const auto& c=unit.camera;   // as draw(): the anchor's place on the map
            const double x=c.cx+(unit.anchorX-c.widthPx/2)/c.pixelsPerWorld(),y=c.cy+(unit.anchorY-c.heightPx/2)/(c.pixelsPerWorld()*c.groundCos());
            t.lon=x*360-180;t.lat=std::atan(std::sinh(pi*(1-2*y)))*180/pi;}
        out.push_back(std::move(t));}
    return out;
}
std::size_t VkLabels::activeCount()const{std::size_t count=0;for(const auto& [key,unit]:units_)if(unit.fade.active())++count;return count;}
bool VkLabels::fading()const{{std::lock_guard<std::mutex> lock(layoutMutex_);if(nextJob_||layoutBusy_||doneLayout_)return true;}return activeCount()!=0;}   // item 7: a pending layout keeps frames coming
void VkLabels::draw(VkCommandBuffer cmd,unsigned slot,const float rotation[4],Stats& stats){
    stats.drawCalls=stats.submittedQuads=stats.descriptorBinds=stats.pushes=stats.commandsSkipped=0;
    if(units_.empty()||camera_.widthPx<=0||camera_.heightPx<=0)return;
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_);VkDeviceSize offset=0;
    vkCmdBindVertexBuffers(cmd,0,1,&vertices_[slot].buffer,&offset);vkCmdBindIndexBuffer(cmd,indices_.buffer,0,VK_INDEX_TYPE_UINT16);
    Batch pending{};Push pendingPush{};bool hasPending=false;
    // Owner request 2026-12-14: skip an identical atlas bind / push repeat (the emulator driver mallocs per command;
    // heapprofd r49181857836 label_gpu.cpp:412-413). Bound sets and push values stay valid across these draws: one
    // pipeline and layout for the whole label pass (Vulkan Guide push-constant lifetime). Tracking is per draw() call.
    unsigned boundPage=~0u;Push pushed{};bool havePush=false;
    const auto flush=[&]{if(!hasPending)return;
        if(pending.page!=boundPage){vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout_,0,1,&pages_[pending.page].set,0,nullptr);
            boundPage=pending.page;++stats.descriptorBinds;}else ++stats.commandsSkipped;
        if(!havePush||std::memcmp(&pendingPush,&pushed,sizeof pushed)!=0){
            vkCmdPushConstants(cmd,layout_,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof pendingPush,&pendingPush);
            pushed=pendingPush;havePush=true;++stats.pushes;}else ++stats.commandsSkipped;
        vkCmdDrawIndexed(cmd,pending.count,1,pending.first,0,0);++stats.drawCalls;hasPending=false;};
    for(const auto& [key,unit]:units_){const float alpha=unit.fade.alpha*unit.tileAlpha;if(alpha<=0)continue;
        const auto& old=unit.camera;
        double anchorX,anchorY;float turn=0;
        if(unit.globe){
            // Globe: re-project the label's own latitude/longitude through this frame's globe view (flat camera deltas
            // are wrong on a sphere); behind the horizon or after leaving the globe it is not drawn.
            if(!globeOn_)continue;
            float px=0,py=0;bool visible=false;globe::project(globeView_,unit.lat,unit.lon,overZero(unit.h,groundZero_,groundRaised_),px,py,visible);
            if(!visible)continue;
            anchorX=px+unit.offX;anchorY=py+unit.offY;
            if(unit.ends.set){float ex[2],ey[2];bool on=false;
                for(int e=0;e<2;++e)globe::project(globeView_,unit.ends.lat[e],unit.ends.lon[e],overZero(unit.h,groundZero_,groundRaised_),ex[e],ey[e],on);
                const float dx=ex[1]-ex[0],dy=ey[1]-ey[0];
                if(std::isfinite(dx)&&std::isfinite(dy)&&std::hypot(dx,dy)>1)turn=std::remainder(std::atan2(dy,dx)-unit.ends.angle,2*3.14159265f);
                if(std::abs(turn)<1e-4f)turn=0;}
        } else {
            const double worldX=old.cx+(unit.anchorX-old.widthPx/2)/old.pixelsPerWorld();
            const double worldY=old.cy+(unit.anchorY-old.heightPx/2)/(old.pixelsPerWorld()*old.groundCos());
            anchorX=(worldX-camera_.cx)*camera_.pixelsPerWorld()+camera_.widthPx/2;
            anchorY=(worldY-camera_.cy)*camera_.pixelsPerWorld()*camera_.groundCos()+camera_.heightPx/2;
        }
        Push base{};std::copy(rotation,rotation+4,base.rotation);base.sdf[1]=alpha;
        // Only the world anchor moves. Glyph/icon pixel sizes stay fixed, including during hides;
        // viewport normalization compensates dimensions and is never a time-based scale channel.
        base.retained[0]=old.widthPx/camera_.widthPx;base.retained[1]=old.heightPx/camera_.heightPx;
        base.retained[2]=float((anchorX-unit.anchorX)*2/camera_.widthPx+(old.widthPx-camera_.widthPx)/camera_.widthPx);
        base.retained[3]=float((anchorY-unit.anchorY)*2/camera_.heightPx+(old.heightPx-camera_.heightPx)/camera_.heightPx);
        // Same camera has exactly the identity transform. Avoid inverse/forward rounding differences
        // becoming false batching boundaries between stationary names with different world anchors.
        if(old.cx==camera_.cx&&old.cy==camera_.cy&&old.zoom==camera_.zoom&&old.density==camera_.density&&
           old.widthPx==camera_.widthPx&&old.heightPx==camera_.heightPx&&old.oblique==camera_.oblique&&old.pitch==camera_.pitch&&old.bearing==camera_.bearing)
            base.retained[2]=base.retained[3]=0;
        // Turned with its street: the shader does rotation * (retained.xy * clip + retained.zw), so the turn goes into the matrix.
        if(turn!=0){const auto move=moveLabel(unit.anchorX,unit.anchorY,float(anchorX),float(anchorY),turn,old.widthPx,old.heightPx,camera_.widthPx,camera_.heightPx);
            const auto& m=move.m;const float det=m[0]*m[3]-m[1]*m[2];
            base.rotation[0]=rotation[0]*m[0]+rotation[1]*m[2];base.rotation[1]=rotation[0]*m[1]+rotation[1]*m[3];
            base.rotation[2]=rotation[2]*m[0]+rotation[3]*m[2];base.rotation[3]=rotation[2]*m[1]+rotation[3]*m[3];
            base.retained[0]=base.retained[1]=1;
            base.retained[2]=(m[3]*move.t[0]-m[1]*move.t[1])/det;base.retained[3]=(m[0]*move.t[1]-m[2]*move.t[0])/det;}
        stats.submittedQuads+=unit.quads.size();
        drawLabelRanges(unit.quads,[&](unsigned index)->const Batch&{return quads_[index].batch;},[&](const Batch& b){
            Push push=base;rgba(b.fill,push.fill);rgba(b.halo,push.halo);push.sdf[0]=b.haloEdge;
            if(b.artwork)push.fill[3]=-1;
            if(b.box[0]>0){push.fill[3]=-2;push.sdf[2]=b.box[0];push.sdf[3]=b.box[1];}
            if(hasPending&&b.first==pending.first+pending.count&&b.page==pending.page&&
               std::memcmp(&push,&pendingPush,sizeof push)==0)pending.count+=b.count;
            else {flush();pending=b;pendingPush=push;hasPending=true;}
        });
    }
    flush();
}
void VkLabels::presented(){
    if(clock_->now-lastCompletionSample_>=1&&(completedShowMs_>=0||completedHideMs_>=0)){
        lastCompletionSample_=clock_->now;
        if(completedShowMs_>=0)diag::log("label fade completed direction=show elapsedMs=%.1f configuredMs=400",completedShowMs_);
        if(completedHideMs_>=0)diag::log("label fade completed direction=hide elapsedMs=%.1f configuredMs=400",completedHideMs_);
    }
    // Receipt is emitted only after presentation, never merely after a queued animation update.
    for(const auto& [key,unit]:units_)if(unit.fade.alpha*unit.tileAlpha>=.15f&&unit.fade.alpha*unit.tileAlpha<=.85f){
        ++totals_->midLabels;if(clock_->now-lastMidSample_>=1){lastMidSample_=clock_->now;diag::log("fade sample label alpha=%.4f elapsedMs=%.1f configuredMs=400",unit.fade.alpha*unit.tileAlpha,(clock_->now-unit.fade.started)*1000);}break;}
    for(const auto& receipt:receipts_)if(!receipt.text->reported.exchange(true)){
        const auto& text=*receipt.text;
        diag::log("text visible tile=%s labels=%zu words=%zu shaped=%zu rasterised=%zu uploadedBytes=%zu snapshot=first-presentation",
            text.tileId.c_str(),text.labels.size(),text.distinctWords,text.shaped,std::size_t(0),receipt.bytes);
    }
    receipts_.clear();
}

}
