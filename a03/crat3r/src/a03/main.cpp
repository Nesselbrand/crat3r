#include <volk.h>
#include <vulkan/vulkan_core.h>

#define GLM_FORCE_RADIANS
#define GLM_FORCE_DEPTH_ZERO_TO_ONE
#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <imgui.h>

#include "core/check_error.hpp"
#include "core/filesystem.hpp"
#include "core/vulkan_app.hpp"

#include "common/buffer.hpp"
#include "common/image.hpp"
#include "common/scene.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

//--------------------------------------------------------------------------------------------------

constexpr uint32_t WIDTH = 1920;
constexpr uint32_t HEIGHT = 1080;
constexpr bool VSYNC = true;

const std::string SCENE = "assets/tokyo.glb";

//--------------------------------------------------------------------------------------------------


struct alignas(16) PointLight {
    glm::vec3 pos;
    float radius;
    glm::vec3 col;
    float intensity;
};

constexpr glm::vec3 hexColor(uint32_t h) {
    return glm::vec3((h >> 16) & 0xFF, (h >> 8) & 0xFF, h & 0xFF) / 255.f;
}

constexpr uint32_t MAX_LIGHTS = 8;
constexpr uint32_t TILE_SIZE = 16;
static_assert(MAX_LIGHTS <= 32);

constexpr PointLight POINT_LIGHTS[MAX_LIGHTS] = {
    PointLight{glm::vec3(0.204881f, 0.109195f, -0.11035f), 0.16f, hexColor(0xFF6AAF), 18.f},
    PointLight{glm::vec3(0.204881f, 0.109195f, -0.073441f), 0.16f, hexColor(0x6573FF), 18.f},
    PointLight{glm::vec3(0.204881f, 0.109195f, -0.036167f), 0.16f, hexColor(0x51A1FF), 18.f},
    PointLight{glm::vec3(-0.108069f, 0.023262f, -0.239644f), 0.2f, hexColor(0xFFA740), 18.f},
    PointLight{glm::vec3(0.210774f, 0.021687f, 0.264325f), 0.2f, hexColor(0xFFA740), 12.f},
    PointLight{glm::vec3(0.028178f, -0.031176f, 0.199417f), 0.1f, hexColor(0x58FF4D), 8.f},
    PointLight{glm::vec3(0.042368f, -0.031176f, 0.214418f), 0.1f, hexColor(0x58FF4D), 8.f},
    PointLight{glm::vec3(-0.144686f, -0.069874f, 0.090418f), 0.2f, hexColor(0xFF731D), 5.f},
};

//--------------------------------------------------------------------------------------------------

constexpr VkFormat SHADOW_MAP_FORMAT = VK_FORMAT_D32_SFLOAT;
constexpr VkExtent2D SHADOW_MAP_EXTENT = {2048, 2048};

constexpr VkSampleCountFlagBits MSAA_SAMPLES = VK_SAMPLE_COUNT_8_BIT;

//--------------------------------------------------------------------------------------------------

struct VertexPushConstants {
    glm::mat4 model;
    glm::mat4 normal;
};

static_assert(sizeof(VertexPushConstants) == 128);

struct ShadowPushConstants {
    glm::mat4 mvp;
};

struct FrameUniformBuffer {
    glm::mat4 viewProj;
    glm::mat4 sunViewProj;
    alignas(256) glm::vec4 cameraAmbient;
    glm::vec4 sunDirection;
    glm::vec4 sunRadiance;
    PointLight lights[MAX_LIGHTS];
    uint32_t lightCount;
    uint32_t tileColumns;
    uint32_t tileSize;
    uint32_t showTiles;
};

static_assert(sizeof(PointLight) == 32);
static_assert(offsetof(FrameUniformBuffer, lights) == 304);
static_assert(offsetof(FrameUniformBuffer, lightCount) == 560);

struct FrameData {
    Buffer uniform;
    Buffer tiles;
    void* tileData{};
    void* mapped{};
    VkDescriptorSet set{};
};

struct MaterialUniformBuffer {
    glm::vec4 baseColor;
    int32_t hasTexture;
    float metallic;
    float roughness;
};

//--------------------------------------------------------------------------------------------------

class Assignment final {
  public:
    void init() {
        VK_CHECK(m_app.init("Crat3r", WIDTH, HEIGHT, VSYNC));

        if (!SCENE.empty()) {
            if (!m_scene.load(SCENE)) {
                fprintf(stderr, "Loading of scene failed!");
                VK_CHECK(VK_ERROR_UNKNOWN);
            }

            m_app.setSceneSize(m_scene.sizeWorld);
            m_app.setCameraAngles(0.47f, 4.08f, m_scene.sizeWorld);
        } else {
            m_app.setCameraAngles(0.57f, 0.96f, 2.f);
        }

        createRenderPass();
        createMaterialDescriptorSetLayout();
        createFrameDescriptorSetLayout();
        createPipelineLayout();
        createPipeline(false);

        createColorResources();
        createDepthResources();
        createFramebuffer();

        createShadowRenderPass();
        createShadowPipelineLayout();
        createPipeline(true);
        createShadowImage();
        createShadowSampler();
        createShadowFramebuffer();

        createVertexBuffers();
        createIndexBuffers();

        createTextures();
        createTextureSampler();

        createMaterialUniformBuffers();
        createFrameUniformBuffers();

        createDescriptorPool();
        createMaterialDescriptorSets();
        createFrameDescriptorSets();
        createTileBuffers();
    }

    void run() {
        m_app.run(
            [&]() { // onRenderUi
                buildUi();
            },
            [&](VkCommandBuffer commandBuffer) { // onRender
                m_scene.updateAnimationState(m_app.getDeltaTime());
                recordCommandBufferShadow(commandBuffer);
                recordCommandBuffer(commandBuffer);
            },
            [&]() { // onResize
                freeTileBuffers();
                freeFramebuffer();
                freeColorResources();
                freeDepthResources();

                createColorResources();
                createDepthResources();
                createFramebuffer();
                createTileBuffers();
            }
        );
    }

    void deinit() {
        const VkDevice device = m_app.getDevice();
        const VmaAllocator allocator = m_app.getAllocator();

        vkDestroyDescriptorSetLayout(device, m_materialDescriptorSetLayout, nullptr);
        vkDestroyDescriptorPool(device, m_descriptorPool, nullptr);
        freeTileBuffers();

        vkDestroyFramebuffer(device, m_shadowFramebuffer, nullptr);
        vkDestroySampler(device, m_shadowSampler, nullptr);
        vkDestroyImageView(device, m_shadowView, nullptr);
        m_shadowImage.deinit(allocator);
        vkDestroyPipeline(device, m_shadowPipeline, nullptr);
        vkDestroyPipelineLayout(device, m_shadowLayout, nullptr);
        vkDestroyRenderPass(device, m_shadowPass, nullptr);

        vkDestroySampler(device, m_textureSampler, nullptr);
        for (const auto& imageView : m_textureImageViews)
            vkDestroyImageView(device, imageView, nullptr);
        for (auto& image : m_textureImages)
            image.deinit(allocator);

        for (auto& buf : m_materialUniformBuffers)
            buf.deinit(allocator);

        for (auto& buf : m_vertexBuffers)
            buf.deinit(allocator);
        for (auto& buf : m_indexBuffers)
            buf.deinit(allocator);

        freeFramebuffer();
        freeDepthResources();
        freeColorResources();

        vkDestroyPipeline(device, m_pipeline, nullptr);
        vkDestroyPipelineLayout(device, m_pipelineLayout, nullptr);
        vkDestroyRenderPass(device, m_renderPass, nullptr);

        vkDestroyDescriptorSetLayout(device, m_frameLayout, nullptr);
        for (auto& frame : m_frames) {
            vmaUnmapMemory(allocator, frame.uniform.allocation);
            frame.uniform.deinit(allocator);
        }
        m_app.deinit();
    }

  private:
    VulkanApp m_app;
    Scene m_scene;

    VkRenderPass m_renderPass;
    VkPipelineLayout m_pipelineLayout;
    VkPipeline m_pipeline;

    VkRenderPass m_shadowPass;
    VkPipelineLayout m_shadowLayout;
    VkPipeline m_shadowPipeline;
    VkFramebuffer m_shadowFramebuffer;
    Image m_shadowImage;
    VkImageView m_shadowView;
    VkSampler m_shadowSampler;

    Image m_colorImage;
    VkImageView m_colorView;
    Image m_depthImage;
    VkImageView m_depthImageView;
    VkFramebuffer m_framebuffer;

    VkDescriptorPool m_descriptorPool;
    VkDescriptorSetLayout m_materialDescriptorSetLayout;
    std::vector<VkDescriptorSet> m_materialDescriptorSets;

    std::vector<Buffer> m_vertexBuffers;
    std::vector<Buffer> m_indexBuffers;

    std::vector<Buffer> m_materialUniformBuffers;

    std::vector<Image> m_textureImages;
    std::vector<VkImageView> m_textureImageViews;
    VkSampler m_textureSampler;

    VkDescriptorSetLayout m_frameLayout;
    std::vector<FrameData> m_frames;

    struct TransparentNode {
        glm::mat4 transform;
        uint32_t meshIdx;
        float dist2;
    };
    std::vector<TransparentNode> m_transparentNodes;

    bool m_showTiles = false;
    bool m_sunRotate = true;
    float m_sunTime = 0.f;
    int m_selectedLighting = 0;

    glm::vec3 m_sunPos{};
    glm::vec3 m_sunDir{};
    glm::vec3 m_sunCol{};
    glm::mat4 m_sunViewProj{};
    float m_sunIntensity = 0.f;
    float m_ambientIntensity = 0.f;
    uint32_t m_numLights = 0;

  private:
    //--------------------------------------------------------------------------------------------------

    void createRenderPass() {
        const VkFormat targetFormat = m_app.getRenderTargetFormat();

        const VkAttachmentDescription colorAttachment{
            .format = targetFormat,
            .samples = MSAA_SAMPLES,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        };

        const VkAttachmentReference colorAttachmentRef{
            .attachment = 0,
            .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        };

        const VkAttachmentDescription depthAttachment{
            .format = VK_FORMAT_D32_SFLOAT,
            .samples = MSAA_SAMPLES,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        };

        const VkAttachmentReference depthAttachmentRef{
            .attachment = 1,
            .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        };

        auto resolveAttachment = colorAttachment;
        resolveAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
        resolveAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        resolveAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        resolveAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        const VkAttachmentReference resolveRef{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};

        const VkSubpassDescription subpass{
            .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
            .colorAttachmentCount = 1,
            .pColorAttachments = &colorAttachmentRef,
            .pResolveAttachments = &resolveRef,
            .pDepthStencilAttachment = &depthAttachmentRef,
        };

        const VkSubpassDependency colorDependency{
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        };

        const VkSubpassDependency depthDependency{
            .srcSubpass = VK_SUBPASS_EXTERNAL,
            .dstSubpass = 0,
            .srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        };

        const std::array attachments = {colorAttachment, depthAttachment, resolveAttachment};
        const std::array dependencies = {colorDependency, depthDependency};

        const VkRenderPassCreateInfo renderPassInfo{
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
            .attachmentCount = attachments.size(),
            .pAttachments = attachments.data(),
            .subpassCount = 1,
            .pSubpasses = &subpass,
            .dependencyCount = dependencies.size(),
            .pDependencies = dependencies.data(),
        };

        VK_CHECK(vkCreateRenderPass(m_app.getDevice(), &renderPassInfo, nullptr, &m_renderPass));
    }

    void createMaterialDescriptorSetLayout() {
        const std::array layoutBindings = {
            VkDescriptorSetLayoutBinding{
                .binding = 0,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            },
            VkDescriptorSetLayoutBinding{
                .binding = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
            },
        };

        const VkDescriptorSetLayoutCreateInfo layoutInfo{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = layoutBindings.size(),
            .pBindings = layoutBindings.data(),
        };

        VK_CHECK(vkCreateDescriptorSetLayout(m_app.getDevice(), &layoutInfo, nullptr, &m_materialDescriptorSetLayout));
    }

    void createFrameDescriptorSetLayout() {
        const std::array bindings{
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
            VkDescriptorSetLayoutBinding{2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
            VkDescriptorSetLayoutBinding{3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
        };
        const VkDescriptorSetLayoutCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = bindings.size(),
            .pBindings = bindings.data(),
        };
        VK_CHECK(vkCreateDescriptorSetLayout(m_app.getDevice(), &info, nullptr, &m_frameLayout));

    }

    void createPipelineLayout() {
        const VkPushConstantRange pushConstant{
            .stageFlags = VK_SHADER_STAGE_VERTEX_BIT,
            .offset = 0,
            .size = sizeof(VertexPushConstants),
        };

        const std::array setLayouts{m_materialDescriptorSetLayout, m_frameLayout};

        const VkPipelineLayoutCreateInfo pipelineLayoutInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .setLayoutCount = setLayouts.size(),
            .pSetLayouts = setLayouts.data(),
            .pushConstantRangeCount = 1,
            .pPushConstantRanges = &pushConstant,
        };

        VK_CHECK(vkCreatePipelineLayout(m_app.getDevice(), &pipelineLayoutInfo, nullptr, &m_pipelineLayout));
    }

    static VkShaderModule createShaderModule(VkDevice device, const std::vector<char>& code) {
        const VkShaderModuleCreateInfo createInfo{
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = code.size(),
            .pCode = reinterpret_cast<const uint32_t*>(code.data()),
        };

        VkShaderModule shaderModule;
        VK_CHECK(vkCreateShaderModule(device, &createInfo, nullptr, &shaderModule));

        return shaderModule;
    }

    void createPipeline(bool shadow) {
        const auto vertShaderCode = Fs::readFile(shadow ? "shaders/a03/shadow.vert.spv" : "shaders/a03/forward.vert.spv");

        const VkShaderModule vertShaderModule = createShaderModule(m_app.getDevice(), vertShaderCode);
        const VkShaderModule fragShaderModule = shadow ? VK_NULL_HANDLE :
            createShaderModule(m_app.getDevice(), Fs::readFile("shaders/a03/forward.frag.spv"));

        const VkPipelineShaderStageCreateInfo vertShaderStageInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT,
            .module = vertShaderModule,
            .pName = "main",
        };

        const VkPipelineShaderStageCreateInfo fragShaderStageInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = fragShaderModule,
            .pName = "main",
        };

        const std::array shaderStages = {
            vertShaderStageInfo,
            fragShaderStageInfo,
        };

        const std::array bindingDescriptions{
            VkVertexInputBindingDescription{
                .binding = 0,
                .stride = sizeof(Scene::Vertex),
                .inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
            },
        };

        const std::array attributeDescriptions{
            VkVertexInputAttributeDescription{
                .location = 0,
                .binding = 0,
                .format = VK_FORMAT_R32G32B32_SFLOAT,
                .offset = offsetof(Scene::Vertex, pos),
            },
            VkVertexInputAttributeDescription{
                .location = 1,
                .binding = 0,
                .format = VK_FORMAT_R32G32_SFLOAT,
                .offset = offsetof(Scene::Vertex, uv),
            },
            VkVertexInputAttributeDescription{2, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Scene::Vertex, normal)},
        };

        const VkPipelineVertexInputStateCreateInfo vertexInputInfo{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .vertexBindingDescriptionCount = bindingDescriptions.size(),
            .pVertexBindingDescriptions = bindingDescriptions.data(),
            .vertexAttributeDescriptionCount = shadow ? 1u : uint32_t(attributeDescriptions.size()),
            .pVertexAttributeDescriptions = attributeDescriptions.data(),
        };

        const VkPipelineInputAssemblyStateCreateInfo inputAssembly{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            .primitiveRestartEnable = VK_FALSE,
        };

        const VkPipelineViewportStateCreateInfo viewportState{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
            .viewportCount = 1,
            .scissorCount = 1,
        };

        const VkPipelineRasterizationStateCreateInfo rasterizer{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .depthClampEnable = VK_FALSE,
            .rasterizerDiscardEnable = VK_FALSE,
            .polygonMode = VK_POLYGON_MODE_FILL,
            .cullMode = VK_CULL_MODE_BACK_BIT,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
            .depthBiasEnable = VK_FALSE,
            .lineWidth = 1.0f,
        };

        const VkPipelineMultisampleStateCreateInfo multisampling{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = shadow ? VK_SAMPLE_COUNT_1_BIT : MSAA_SAMPLES,
            .sampleShadingEnable = VK_FALSE,
        };

        const VkPipelineColorBlendAttachmentState colorBlendAttachment{
            .blendEnable = VK_TRUE,
            .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
            .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO,
            .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .alphaBlendOp = VK_BLEND_OP_ADD,
            .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT,
        };

        const VkPipelineDepthStencilStateCreateInfo depthStencilState{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable = VK_TRUE,
            .depthWriteEnable = VK_TRUE,
            .depthCompareOp = VK_COMPARE_OP_LESS,
            .depthBoundsTestEnable = VK_FALSE,
            .stencilTestEnable = VK_FALSE,
        };

        const VkPipelineColorBlendStateCreateInfo colorBlending{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1,
            .pAttachments = &colorBlendAttachment,
        };

        const std::array dynamicStates = {
            VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE
        };

        const VkPipelineDynamicStateCreateInfo dynamicState{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
            .dynamicStateCount = dynamicStates.size(),
            .pDynamicStates = dynamicStates.data(),
        };

        const VkGraphicsPipelineCreateInfo pipelineInfo{
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .stageCount = shadow ? 1u : uint32_t(shaderStages.size()),
            .pStages = shaderStages.data(),
            .pVertexInputState = &vertexInputInfo,
            .pInputAssemblyState = &inputAssembly,
            .pViewportState = &viewportState,
            .pRasterizationState = &rasterizer,
            .pMultisampleState = &multisampling,
            .pDepthStencilState = &depthStencilState,
            .pColorBlendState = shadow ? nullptr : &colorBlending,
            .pDynamicState = &dynamicState,
            .layout = shadow ? m_shadowLayout : m_pipelineLayout,
            .renderPass = shadow ? m_shadowPass : m_renderPass,
            .subpass = 0,
            .basePipelineHandle = VK_NULL_HANDLE,
        };

        VK_CHECK(vkCreateGraphicsPipelines(m_app.getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr,
                                           shadow ? &m_shadowPipeline : &m_pipeline));

        vkDestroyShaderModule(m_app.getDevice(), fragShaderModule, nullptr);
        vkDestroyShaderModule(m_app.getDevice(), vertShaderModule, nullptr);
    }

    void createColorResources() {
        const VkFormat format = m_app.getRenderTargetFormat();
        const VkExtent2D extent = m_app.getRenderTargetExtent();
        VK_CHECK(m_colorImage.init(m_app.getAllocator(), VK_IMAGE_TYPE_2D, format,
                                   {extent.width, extent.height, 1}, MSAA_SAMPLES, VK_IMAGE_TILING_OPTIMAL,
                                   VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
        const VkImageViewCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = m_colorImage.image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = format,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        };
        VK_CHECK(vkCreateImageView(m_app.getDevice(), &info, nullptr, &m_colorView));
    }

    void freeColorResources() {
        vkDestroyImageView(m_app.getDevice(), m_colorView, nullptr);
        m_colorImage.deinit(m_app.getAllocator());
    }

    void createDepthResources() {
        const VkFormat format = VK_FORMAT_D32_SFLOAT;
        const VkExtent2D extent = m_app.getRenderTargetExtent();

        VK_CHECK(m_depthImage.init(
            m_app.getAllocator(),
            VK_IMAGE_TYPE_2D,
            format,
            {extent.width, extent.height, 1},
            MSAA_SAMPLES,
            VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        ));

        const VkImageViewCreateInfo imageViewInfo{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = m_depthImage.image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = format,
            .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1},
        };
        VK_CHECK(vkCreateImageView(m_app.getDevice(), &imageViewInfo, nullptr, &m_depthImageView));
    }

    void freeDepthResources() {
        vkDestroyImageView(m_app.getDevice(), m_depthImageView, nullptr);
        m_depthImage.deinit(m_app.getAllocator());
    }

    void createFramebuffer() {
        const std::array attachments = {m_colorView, m_depthImageView, m_app.getRenderTargetImageView()};
        const VkExtent2D imageExtent = m_app.getRenderTargetExtent();

        const VkFramebufferCreateInfo framebufferInfo{
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = m_renderPass,
            .attachmentCount = attachments.size(),
            .pAttachments = attachments.data(),
            .width = imageExtent.width,
            .height = imageExtent.height,
            .layers = 1,
        };

        VK_CHECK(vkCreateFramebuffer(m_app.getDevice(), &framebufferInfo, nullptr, &m_framebuffer));
    }

    void freeFramebuffer() {
        vkDestroyFramebuffer(m_app.getDevice(), m_framebuffer, nullptr);
    }

    void createShadowRenderPass() {
        const VkAttachmentDescription depth{
            .format = SHADOW_MAP_FORMAT,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        };
        const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        const VkSubpassDescription subpass{
            .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
            .pDepthStencilAttachment = &ref,
        };
        constexpr auto tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        const std::array deps{
            VkSubpassDependency{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, tests,
                                VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT},
            VkSubpassDependency{0, VK_SUBPASS_EXTERNAL, tests, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT},
        };
        const VkRenderPassCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
            .attachmentCount = 1,
            .pAttachments = &depth,
            .subpassCount = 1,
            .pSubpasses = &subpass,
            .dependencyCount = deps.size(),
            .pDependencies = deps.data(),
        };
        VK_CHECK(vkCreateRenderPass(m_app.getDevice(), &info, nullptr, &m_shadowPass));
    }

    void createShadowPipelineLayout() {
        const VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(ShadowPushConstants)};
        const VkPipelineLayoutCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .pushConstantRangeCount = 1,
            .pPushConstantRanges = &range,
        };
        VK_CHECK(vkCreatePipelineLayout(m_app.getDevice(), &info, nullptr, &m_shadowLayout));
    }

    void createShadowImage() {
        VK_CHECK(m_shadowImage.init(m_app.getAllocator(), VK_IMAGE_TYPE_2D, SHADOW_MAP_FORMAT,
                                   {SHADOW_MAP_EXTENT.width, SHADOW_MAP_EXTENT.height, 1},
                                   VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
                                   VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
        const VkImageViewCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = m_shadowImage.image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = SHADOW_MAP_FORMAT,
            .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1},
        };
        VK_CHECK(vkCreateImageView(m_app.getDevice(), &info, nullptr, &m_shadowView));
    }

    void createShadowSampler() {
        const VkSamplerCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = VK_FILTER_NEAREST,
            .minFilter = VK_FILTER_NEAREST,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
            .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
        };
        VK_CHECK(vkCreateSampler(m_app.getDevice(), &info, nullptr, &m_shadowSampler));
    }

    void createShadowFramebuffer() {
        const VkFramebufferCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = m_shadowPass,
            .attachmentCount = 1,
            .pAttachments = &m_shadowView,
            .width = SHADOW_MAP_EXTENT.width,
            .height = SHADOW_MAP_EXTENT.height,
            .layers = 1,
        };
        VK_CHECK(vkCreateFramebuffer(m_app.getDevice(), &info, nullptr, &m_shadowFramebuffer));
    }

    void createVertexBuffers() {
        m_vertexBuffers.reserve(m_scene.meshes.size());

        for (const auto& mesh : m_scene.meshes) {
            const VkDeviceSize size = sizeof(mesh.vertices[0]) * mesh.vertices.size();

            m_vertexBuffers.push_back(
                uploadBufferWithStaging(mesh.vertices.data(), size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)
            );
        }
    }

    void createIndexBuffers() {
        m_indexBuffers.reserve(m_scene.meshes.size());

        for (const auto& mesh : m_scene.meshes) {
            const VkDeviceSize size = sizeof(mesh.indices[0]) * mesh.indices.size();

            m_indexBuffers.push_back(
                uploadBufferWithStaging(mesh.indices.data(), size, VK_BUFFER_USAGE_INDEX_BUFFER_BIT)
            );
        }
    }

    void createTextures() {
        const VmaAllocator allocator = m_app.getAllocator();

        m_textureImages.reserve(m_scene.textures.size());
        m_textureImageViews.reserve(m_scene.textures.size());

        for (const auto& texture : m_scene.textures) {
            const uint8_t* imageData = texture.data.data();
            const VkDeviceSize imageSize = texture.data.size();
            const VkExtent3D extent = {texture.width, texture.height, 1};

            Image image = uploadImageWithStaging(
                imageData,
                imageSize,
                VK_IMAGE_TYPE_2D,
                texture.format,
                extent,
                VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            );

            // image view
            const VkImageViewCreateInfo viewInfo{
                .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                .image = image.image,
                .viewType = VK_IMAGE_VIEW_TYPE_2D,
                .format = texture.format,
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
            };

            VkImageView imageView;
            VK_CHECK(vkCreateImageView(m_app.getDevice(), &viewInfo, nullptr, &imageView));

            m_textureImages.push_back(image);
            m_textureImageViews.push_back(imageView);
        }
    }

    void createTextureSampler() {
        const VkSamplerCreateInfo samplerInfo{
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = VK_FILTER_LINEAR,
            .minFilter = VK_FILTER_LINEAR,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
            .addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
            .addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
            .mipLodBias = 0.f,
            .anisotropyEnable = VK_FALSE,
            .maxAnisotropy = 1.f,
            .compareEnable = VK_FALSE,
            .compareOp = VK_COMPARE_OP_ALWAYS,
            .minLod = 0.f,
            .maxLod = 0.f,
            .borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK,
            .unnormalizedCoordinates = VK_FALSE,
        };

        VK_CHECK(vkCreateSampler(m_app.getDevice(), &samplerInfo, nullptr, &m_textureSampler))
    }

    void createMaterialUniformBuffers() {
        m_materialUniformBuffers.reserve(m_scene.materials.size());

        for (const auto& material : m_scene.materials) {
            const MaterialUniformBuffer uniformBuffer{
                .baseColor = glm::vec4(material.colDiffuse, material.opacity),
                .hasTexture = material.texDiffuseIdx.has_value(),
                .metallic = material.metallic,
                .roughness = material.roughness,
            };

            m_materialUniformBuffers.push_back(uploadBufferWithStaging(
                &uniformBuffer, sizeof(MaterialUniformBuffer), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT
            ));
        }
    }

    void createFrameUniformBuffers() {
        const uint32_t framesInFlight = m_app.getSwapchain().getMaxFramesInFlight();
        m_frames.resize(framesInFlight);
        const auto allocator = m_app.getAllocator();
        for (auto& frame : m_frames) {
            VK_CHECK(frame.uniform.init(allocator, sizeof(FrameUniformBuffer), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT));
            VK_CHECK(vmaMapMemory(allocator, frame.uniform.allocation, &frame.mapped));
        }
    }

    void createDescriptorPool() {
        const uint32_t numMaterials = m_scene.materials.size();
        const uint32_t framesInFlight = m_app.getSwapchain().getMaxFramesInFlight();

        const std::array poolSizes = {
            VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, framesInFlight},
            VkDescriptorPoolSize{
                .type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount = numMaterials + 2 * framesInFlight,
            },
            VkDescriptorPoolSize{
                .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .descriptorCount = numMaterials + framesInFlight,
            },
        };

        const VkDescriptorPoolCreateInfo poolInfo{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = numMaterials + framesInFlight,
            .poolSizeCount = poolSizes.size(),
            .pPoolSizes = poolSizes.data(),
        };

        VK_CHECK(vkCreateDescriptorPool(m_app.getDevice(), &poolInfo, nullptr, &m_descriptorPool));
    }

    void createMaterialDescriptorSets() {
        const uint32_t numMaterials = m_scene.materials.size();

        const std::vector<VkDescriptorSetLayout> layouts(numMaterials, m_materialDescriptorSetLayout);

        const VkDescriptorSetAllocateInfo allocInfo{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = m_descriptorPool,
            .descriptorSetCount = numMaterials,
            .pSetLayouts = layouts.data(),
        };

        m_materialDescriptorSets.resize(numMaterials);
        VK_CHECK(vkAllocateDescriptorSets(m_app.getDevice(), &allocInfo, m_materialDescriptorSets.data()));

        for (uint32_t i = 0; i < numMaterials; i++) {
            const auto& material = m_scene.materials[i];

            const VkDescriptorImageInfo imageInfo{
                .sampler = m_textureSampler,
                .imageView = m_textureImageViews[material.texDiffuseIdx.value_or(0)],
                .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            };

            const VkDescriptorBufferInfo bufferInfo{
                .buffer = m_materialUniformBuffers[i].buffer,
                .offset = 0,
                .range = VK_WHOLE_SIZE,
            };

            const std::array descriptorWrites = {
                VkWriteDescriptorSet{
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = m_materialDescriptorSets[i],
                    .dstBinding = 0,
                    .dstArrayElement = 0,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    .pImageInfo = &imageInfo,
                },
                VkWriteDescriptorSet{
                    .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                    .dstSet = m_materialDescriptorSets[i],
                    .dstBinding = 1,
                    .dstArrayElement = 0,
                    .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                    .pBufferInfo = &bufferInfo,
                },
            };

            vkUpdateDescriptorSets(m_app.getDevice(), descriptorWrites.size(), descriptorWrites.data(), 0, nullptr);
        }
    }

    void createFrameDescriptorSets() {
        const VkDescriptorSetAllocateInfo alloc{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = m_descriptorPool,
            .descriptorSetCount = 1,
            .pSetLayouts = &m_frameLayout,
        };
        for (auto& frame : m_frames) {
            VK_CHECK(vkAllocateDescriptorSets(m_app.getDevice(), &alloc, &frame.set));
            const VkDescriptorBufferInfo vertex{frame.uniform.buffer, 0, 2 * sizeof(glm::mat4)};
            const VkDescriptorImageInfo shadow{m_shadowSampler, m_shadowView,
                                               VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
            constexpr auto offset = offsetof(FrameUniformBuffer, cameraAmbient);
            const VkDescriptorBufferInfo fragment{frame.uniform.buffer, offset, sizeof(FrameUniformBuffer) - offset};
            const std::array writes{
                VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.set, 0, 0, 1,
                                     VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &vertex},
                VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.set, 1, 0, 1,
                                     VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &fragment},
                VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.set, 2, 0, 1,
                                     VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &shadow},
            };
            vkUpdateDescriptorSets(m_app.getDevice(), writes.size(), writes.data(), 0, nullptr);
        }
    }

    //--------------------------------------------------------------------------------------------------

    void recordCommandBufferShadow(VkCommandBuffer commandBuffer) {
        constexpr auto extent = SHADOW_MAP_EXTENT;
        const VkClearValue clear{.depthStencil = {1.f, 0}};
        const VkRenderPassBeginInfo info{
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = m_shadowPass,
            .framebuffer = m_shadowFramebuffer,
            .renderArea = {{0, 0}, extent},
            .clearValueCount = 1,
            .pClearValues = &clear,
        };
        vkCmdBeginRenderPass(commandBuffer, &info, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowPipeline);
        const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
        vkCmdSetScissor(commandBuffer, 0, 1, &info.renderArea);
        vkCmdSetDepthWriteEnable(commandBuffer, VK_TRUE);
        m_scene.traverseNodes([&](const glm::mat4& model, uint32_t meshIdx) {
            const auto& mesh = m_scene.meshes[meshIdx];
            if (m_scene.materials[mesh.materialIdx].alphaMode != Scene::Material::AlphaMode::Opaque) return;
            const ShadowPushConstants pc{m_sunViewProj * model};
            vkCmdPushConstants(commandBuffer, m_shadowLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);
            drawMesh(commandBuffer, meshIdx);
        });
        vkCmdEndRenderPass(commandBuffer);
    }

    void recordCommandBuffer(VkCommandBuffer commandBuffer) {
        const uint32_t currentFrame = m_app.getSwapchain().getCurrentFrameIdx();
        const VkExtent2D extent = m_app.getRenderTargetExtent();

        updateFrameUniformBuffer(currentFrame);

        const VkClearColorValue clearDay{0.55f, 0.75f, 0.9f, 1.0f};
        const VkClearColorValue clearNight{0.003f, 0.002f, 0.002f, 1.f};
        const std::array clearValues = {
            VkClearValue{.color = (m_selectedLighting == 0) ? clearDay : clearNight},
            VkClearValue{.depthStencil = {1.f, 0}},
        };

        const VkRenderPassBeginInfo renderPassInfo{
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .renderPass = m_renderPass,
            .framebuffer = m_framebuffer,
            .renderArea{.offset = {0, 0}, .extent = extent},
            .clearValueCount = clearValues.size(),
            .pClearValues = clearValues.data(),
        };

        vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

        const VkViewport viewport{
            .x = 0.0f,
            .y = 0.0f,
            .width = static_cast<float>(extent.width),
            .height = static_cast<float>(extent.height),
            .minDepth = 0.0f,
            .maxDepth = 1.0f,
        };
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);

        const VkRect2D scissor{
            .offset = {0, 0},
            .extent = extent,
        };
        vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);

        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout,
                                1, 1, &m_frames[currentFrame].set, 0, nullptr);

        vkCmdSetDepthWriteEnable(commandBuffer, VK_TRUE);

        m_transparentNodes.clear();

        m_scene.traverseNodes([&](const glm::mat4& transform, uint32_t meshIdx) {
            if (m_scene.materials[m_scene.meshes[meshIdx].materialIdx].alphaMode ==
                Scene::Material::AlphaMode::Opaque) {
                makeDrawCall(commandBuffer, transform, meshIdx);
            } else {
                const glm::vec3 d = glm::vec3(transform[3]) - m_app.getCameraPos();
                m_transparentNodes.push_back({transform, meshIdx, glm::dot(d, d)});
            }
        });

        vkCmdSetDepthWriteEnable(commandBuffer, VK_FALSE);

        std::sort(m_transparentNodes.begin(), m_transparentNodes.end(), [&](const auto& a, const auto& b) {
            return a.dist2 > b.dist2;
        });

        for (const auto& node : m_transparentNodes) {
            makeDrawCall(commandBuffer, node.transform, node.meshIdx);
        }

        vkCmdEndRenderPass(commandBuffer);
    }

    void makeDrawCall(
        VkCommandBuffer commandBuffer, const glm::mat4& model, uint32_t meshIdx
    ) {
        const auto& mesh = m_scene.meshes[meshIdx];
        const uint32_t materialIdx = mesh.materialIdx;

        const VertexPushConstants pc{model, glm::mat4(glm::inverseTranspose(glm::mat3(model)))};
        vkCmdPushConstants(commandBuffer, m_pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);

        vkCmdBindDescriptorSets(
            commandBuffer,
            VK_PIPELINE_BIND_POINT_GRAPHICS,
            m_pipelineLayout,
            0,
            1,
            &m_materialDescriptorSets[materialIdx],
            0,
            nullptr
        );

        drawMesh(commandBuffer, meshIdx);
    }

    void drawMesh(VkCommandBuffer commandBuffer, uint32_t meshIdx) {
        const auto& mesh = m_scene.meshes[meshIdx];
        const auto& vertexBuffer = m_vertexBuffers[meshIdx];
        const auto& indexBuffer = m_indexBuffers[meshIdx];

        const size_t numIndices = mesh.indices.size();
        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(commandBuffer, 0, 1, &vertexBuffer.buffer, &offset);

        vkCmdBindIndexBuffer(commandBuffer, indexBuffer.buffer, 0, VK_INDEX_TYPE_UINT32);

        vkCmdDrawIndexed(commandBuffer, numIndices, 1, 0, 0, 0);
    }

    static uint32_t tileCount(uint32_t pixels) {
        return (pixels + TILE_SIZE - 1) / TILE_SIZE;
    }

    void createTileBuffers() {
        const auto extent = m_app.getRenderTargetExtent();
        const auto bytes = sizeof(uint32_t) * tileCount(extent.width) * tileCount(extent.height);
        const auto allocator = m_app.getAllocator();
        for (auto& frame : m_frames) {
            VK_CHECK(frame.tiles.init(allocator, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT));
            VK_CHECK(vmaMapMemory(allocator, frame.tiles.allocation, &frame.tileData));
            const VkDescriptorBufferInfo buffer{frame.tiles.buffer, 0, bytes};
            const VkWriteDescriptorSet write{
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstSet = frame.set,
                .dstBinding = 3,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pBufferInfo = &buffer,
            };
            vkUpdateDescriptorSets(m_app.getDevice(), 1, &write, 0, nullptr);
        }
    }

    void freeTileBuffers() {
        const auto allocator = m_app.getAllocator();
        for (auto& frame : m_frames) {
            vmaUnmapMemory(allocator, frame.tiles.allocation);
            frame.tiles.deinit(allocator);
        }
    }

    static uint32_t intersectLights(const FrameUniformBuffer& data, const glm::vec4& plane) {
        const float scale = glm::length(glm::vec3(plane));
        uint32_t mask = 0;
        for (uint32_t i = 0; i < data.lightCount; ++i) {
            const auto& light = data.lights[i];
            if (glm::dot(plane, glm::vec4(light.pos, 1.f)) >= -light.radius * scale)
                mask |= 1u << i;
        }
        return mask;
    }

    void updateTiles(FrameData& frame, FrameUniformBuffer& data) {
        const auto extent = m_app.getRenderTargetExtent();
        data.tileColumns = tileCount(extent.width);
        data.tileSize = TILE_SIZE;
        data.showTiles = m_showTiles;
        const auto rows = glm::transpose(data.viewProj);
        const auto slice = [&](uint32_t index, uint32_t pixels, glm::vec4 axis) {
            const float lo = 2.f * (index * TILE_SIZE) / pixels - 1.f;
            const float hi = 2.f * ((index + 1) * TILE_SIZE) / pixels - 1.f;
            return intersectLights(data, axis - lo * rows[3]) & intersectLights(data, hi * rows[3] - axis);
        };
        if (data.lightCount == 0) {
            std::memset(frame.tileData, 0, sizeof(uint32_t) * data.tileColumns * tileCount(extent.height));
            return;
        }

        std::vector<uint32_t> columns(data.tileColumns);
        for (uint32_t x = 0; x < data.tileColumns; ++x)
            columns[x] = slice(x, extent.width, rows[0]);

        auto* masks = static_cast<uint32_t*>(frame.tileData);
        for (uint32_t y = 0; y < tileCount(extent.height); ++y) {
            const auto row = slice(y, extent.height, rows[1]);
            for (auto column : columns)
                *masks++ = column & row;
        }
    }

    void updateFrameUniformBuffer(uint32_t currentFrame) {
        FrameUniformBuffer data{};
        data.viewProj = m_app.getProjMat() * m_app.getViewMat();
        data.sunViewProj = m_sunViewProj;
        data.cameraAmbient = glm::vec4(m_app.getCameraPos(), m_ambientIntensity);
        data.sunDirection = glm::vec4(m_sunDir, 0.f);
        data.sunRadiance = glm::vec4(m_sunCol, m_sunIntensity);
        std::copy_n(POINT_LIGHTS, m_numLights, data.lights);
        data.lightCount = m_numLights;
        updateTiles(m_frames[currentFrame], data);
        std::memcpy(m_frames[currentFrame].mapped, &data, sizeof(data));

    }

    //--------------------------------------------------------------------------------------------------

    void buildUi() {
        ImGui::Text("Lighting");
        ImGui::Separator();

        static const char* items[]{"Daytime", "Nighttime"};
        ImGui::Combo("##Lighting", &m_selectedLighting, items, IM_ARRAYSIZE(items));
        if (m_selectedLighting == 0) {
            m_sunIntensity = 5.f;
            m_ambientIntensity = 0.1f;
            m_numLights = 0;
        } else {
            m_sunIntensity = 0.f;
            m_ambientIntensity = 0.01f;
            m_numLights = MAX_LIGHTS;
        }

        ImGui::Checkbox("Tile light count", &m_showTiles);
        ImGui::Checkbox("Rotate Sun", &m_sunRotate);
        if (m_sunRotate) {
            m_sunTime += m_app.getDeltaTime() * 0.2f;
        }

        m_sunPos = {glm::cos(m_sunTime), 1.f, glm::sin(m_sunTime)};
        m_sunDir = glm::normalize(-m_sunPos);
        m_sunCol = glm::vec3(1.f, 0.92f, 0.82f);

        glm::mat4 view = glm::lookAt(m_sunPos, glm::vec3(0.f), glm::vec3(0.f, 1.f, 0.f));
        glm::mat4 proj = glm::ortho(-0.5f, 0.5f, -0.5f, 0.5f, 1.f, 2.f);
        proj[1][1] *= -1.f;
        m_sunViewProj = proj * view;

        ImGui::NewLine();

        if (!m_scene.nodes.empty()) {
            ImGui::Text("Scene '%s'", m_scene.name.c_str());
            ImGui::Separator();
            ImGui::Text("Nodes     : %d", static_cast<uint32_t>(m_scene.nodes.size()));
            ImGui::Text("Meshes    : %d", static_cast<uint32_t>(m_scene.meshes.size()));
            ImGui::Text("Materials : %d", static_cast<uint32_t>(m_scene.materials.size()));
            ImGui::Text("Textures  : %d", static_cast<uint32_t>(m_scene.textures.size()));
        }
    }

    //--------------------------------------------------------------------------------------------------

    Buffer uploadBufferWithStaging(const void* data, VkDeviceSize size, VkBufferUsageFlags usage) {
        const VmaAllocator allocator = m_app.getAllocator();

        Buffer stagingBuffer{};
        VK_CHECK(stagingBuffer.init(
            allocator,
            size,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
        ));

        void* mapped;
        VK_CHECK(vmaMapMemory(allocator, stagingBuffer.allocation, &mapped));
        std::memcpy(mapped, data, size);
        vmaUnmapMemory(allocator, stagingBuffer.allocation);

        Buffer resultBuffer{};
        VK_CHECK(resultBuffer.init(
            allocator,
            size,
            usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, // required for copy
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        ));

        VK_CHECK(m_app.executeSingleTimeCommand([&](VkCommandBuffer commandBuffer) {
            const VkBufferCopy copyRegion{.size = size};
            vkCmdCopyBuffer(commandBuffer, stagingBuffer.buffer, resultBuffer.buffer, 1, &copyRegion);
        }));

        stagingBuffer.deinit(allocator);

        return resultBuffer;
    }

    Image uploadImageWithStaging(
        const void* data,
        VkDeviceSize size,
        VkImageType imageType,
        VkFormat format,
        VkExtent3D extent,
        VkImageUsageFlags usage,
        VkImageLayout finalLayout
    ) {
        const VmaAllocator allocator = m_app.getAllocator();

        Buffer stagingBuffer{};
        VK_CHECK(stagingBuffer.init(
            allocator,
            size,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
        ));

        void* mapped;
        VK_CHECK(vmaMapMemory(allocator, stagingBuffer.allocation, &mapped));
        std::memcpy(mapped, data, size);
        vmaUnmapMemory(allocator, stagingBuffer.allocation);

        Image resultImage{};
        VK_CHECK(resultImage.init(
            allocator,
            imageType,
            format,
            extent,
            VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_TILING_OPTIMAL,
            usage | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        ));

        VK_CHECK(m_app.executeSingleTimeCommand([&](VkCommandBuffer commandBuffer) {
            const auto transferLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            resultImage.transitionLayout(commandBuffer, format, VK_IMAGE_LAYOUT_UNDEFINED, transferLayout);

            const VkBufferImageCopy region{
                .bufferOffset = 0,
                .bufferRowLength = 0,
                .bufferImageHeight = 0,
                .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                .imageOffset = {0, 0, 0},
                .imageExtent = extent,
            };
            vkCmdCopyBufferToImage(commandBuffer, stagingBuffer.buffer, resultImage.image, transferLayout, 1, &region);

            resultImage.transitionLayout(commandBuffer, format, transferLayout, finalLayout);
        }));

        stagingBuffer.deinit(allocator);

        return resultImage;
    }
};

//--------------------------------------------------------------------------------------------------

int main() {
    Assignment app;
    app.init();
    app.run();
    app.deinit();

    return EXIT_SUCCESS;
}
