// B1b-1: a graph node compiled for the descriptor-heap path.
//
// This is the first graph integration slice: a compute node with a null pipeline layout and
// VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT, receiving two heap indices through
// RenderGraphNodeContext::PushData. It deliberately leaves the legacy descriptor path in place for the
// nodes that have not been converted yet; the remaining shader/test conversion is B1b-2.

#include <vulkan/vulkan.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <span>

#include "DescriptorHeapService.h"
#include "GraphicsTestEnv.h"
#include "RenderGraph/RenderGraphBuilder.h"
#include "RenderResourceManager.h"

using namespace Muyo;
using namespace Muyo::RenderGraph;

TEST_CASE_METHOD(Muyo::GraphicsTestEnv, "RenderGraphBuilder: a repeated build reuses the compiled pipeline",
                 "[RenderGraphBuilder][DescriptorHeap]")
{
    // B2c/#17. The pipeline cache is keyed on the shader hashes, PSODesc, attachment formats and
    // specialization values and owns the pipelines, so a second Build must return the same handle and
    // the compiled node must not destroy it. Execute() after that Build proves the handle is still valid:
    // a destroyed cached pipeline is an invalid-handle VUID, not a silent miss.
    VkRenderDevice* device = GetRendererDevice();
    if (!device->IsDescriptorHeapEnabled())
    {
        SKIP("descriptor heap not enabled on this device; B2c records the row as a gap, not a pass");
    }

    BufferResource* pOut = GetRenderResourceManager()->AllocateBuffer("PipelineCacheOut", 2 * sizeof(uint32_t),
                                                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                          VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                                                          VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                                      VMA_MEMORY_USAGE_CPU_TO_GPU);
    REQUIRE(pOut != nullptr);

    RenderGraphBuilder builder(GetRendererGraphServices());
    builder.ImportResource("PipelineCacheOut", pOut);
    RenderGraphNodeCreateInfo node{.nodeName = "PipelineCacheNode",
                                   .queueType = QueueType::COMPUTE,
                                   .resourceUses = {{.handle = ResourceHandle("PipelineCacheOut"),
                                                     .io = ResourceIOType::WRITE,
                                                     .usage = ResourceUsage::STORAGE_BUFFER,
                                                     .kind = ResourceKind::BUFFER}},
                                   .shaderNames = {"testSpecConstant.comp.heap"},
                                   .specializationConstants = {{.id = 0, .value = 7}, {.id = 1, .value = 3}},
                                   .execute = [](RenderGraphNodeContext& ctx)
                                   {
                                       const std::optional<uint32_t> output =
                                           ctx.GetHeapIndex("PipelineCacheOut", ResourceUsage::STORAGE_BUFFER);
                                       REQUIRE(output.has_value());
                                       struct Push
                                       {
                                           uint32_t x;
                                           uint32_t y;
                                       };
                                       const Push push{*output, 0};
                                       ctx.PushData(0, std::as_bytes(std::span{&push, 1}));
                                       vkCmdDispatch(ctx.commandBuffer, 1, 1, 1);
                                   }};
    builder.AddNode(node);
    builder.Build();
    const VkPipeline first = builder.GetCompiledGraph().GetNodes().front().pipeline;
    REQUIRE(first != VK_NULL_HANDLE);

    // Unchanged declaration: the same pipeline handle, still owned by the cache.
    builder.Build();
    CHECK(builder.GetCompiledGraph().GetNodes().front().pipeline == first);

    // Execute the cached pipeline. If the second Build destroyed it and the cache returned a dangling
    // handle, the debug callback aborts here on the invalid handle.
    builder.Execute();

    // A different specialization value is a different pipeline; the original node keeps the cached one.
    RenderGraphNodeCreateInfo other = node;
    other.nodeName = "PipelineCacheNode2";
    other.specializationConstants[0].value = 9;
    builder.AddNode(other);
    builder.Build();
    VkPipeline otherPipeline = VK_NULL_HANDLE;
    VkPipeline originalPipeline = VK_NULL_HANDLE;
    for (const CompiledRenderGraphNode& compiled : builder.GetCompiledGraph().GetNodes())
    {
        if (compiled.name == "PipelineCacheNode") originalPipeline = compiled.pipeline;
        if (compiled.name == "PipelineCacheNode2") otherPipeline = compiled.pipeline;
    }
    REQUIRE(otherPipeline != VK_NULL_HANDLE);
    CHECK(otherPipeline != first);
    CHECK(originalPipeline == first);
}

TEST_CASE_METHOD(Muyo::GraphicsTestEnv, "RenderGraphBuilder: a persistent builder rebuilds across rotating imports",
                 "[RenderGraphBuilder][DescriptorHeap]")
{
    // B2c-2: the app keeps one builder and calls Build() per frame; the acquired swapchain image rotates,
    // so the only declaration that changes per frame is the Present import. This is the same pattern with
    // three buffer imports: every Build must reuse the output descriptor and the pipeline while acquiring
    // a descriptor for the newly imported input, and every execution must read the buffer imported for
    // that frame.
    VkRenderDevice* device = GetRendererDevice();
    if (!device->IsDescriptorHeapEnabled())
    {
        SKIP("descriptor heap not enabled on this device; B2c-2 records the row as a gap, not a pass");
    }

    std::array<BufferResource*, 3> inputs{};
    for (int i = 0; i < 3; ++i)
    {
        inputs[i] = GetRenderResourceManager()->AllocateBuffer(
            "RotatingInput" + std::to_string(i), sizeof(uint32_t),
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VMA_MEMORY_USAGE_CPU_TO_GPU);
        REQUIRE(inputs[i] != nullptr);
        const uint32_t value = static_cast<uint32_t>(10 * (i + 1));
        inputs[i]->SetData(&value, sizeof(value));
    }
    BufferResource* pOutput = GetRenderResourceManager()->AllocateBuffer(
        "RotatingOutput", sizeof(uint32_t),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
    REQUIRE(pOutput != nullptr);

    RenderGraphBuilder builder(GetRendererGraphServices());
    builder.ImportResource("RotatingInput", inputs[0]);
    builder.ImportResource("RotatingOutput", pOutput);
    builder.AddNode(RenderGraphNodeCreateInfo{.nodeName = "RotatingCopy",
                                              .queueType = QueueType::COMPUTE,
                                              .resourceUses = {{.handle = ResourceHandle("RotatingInput"),
                                                                .io = ResourceIOType::READ,
                                                                .usage = ResourceUsage::STORAGE_BUFFER,
                                                                .kind = ResourceKind::BUFFER},
                                                               {.handle = ResourceHandle("RotatingOutput"),
                                                                .io = ResourceIOType::WRITE,
                                                                .usage = ResourceUsage::STORAGE_BUFFER,
                                                                .kind = ResourceKind::BUFFER}},
                                              .shaderNames = {"copyBuffer.comp.heap"},
                                              .execute = [](RenderGraphNodeContext& ctx)
                                              {
                                                  const std::optional<uint32_t> input =
                                                      ctx.GetHeapIndex("RotatingInput", ResourceUsage::STORAGE_BUFFER);
                                                  const std::optional<uint32_t> output =
                                                      ctx.GetHeapIndex("RotatingOutput", ResourceUsage::STORAGE_BUFFER);
                                                  REQUIRE(input.has_value());
                                                  REQUIRE(output.has_value());
                                                  struct Push
                                                  {
                                                      uint32_t byteCount;
                                                      uint32_t inputIndex;
                                                      uint32_t outputIndex;
                                                  };
                                                  const Push push{sizeof(uint32_t), *input, *output};
                                                  ctx.PushData(0, std::as_bytes(std::span{&push, 1}));
                                                  vkCmdDispatch(ctx.commandBuffer, 1, 1, 1);
                                              }});

    VkPipeline firstPipeline = VK_NULL_HANDLE;
    for (int frame = 0; frame < 6; ++frame)
    {
        builder.ImportResource("RotatingInput", inputs[frame % 3]);
        builder.Build();
        const VkPipeline pipeline = builder.GetCompiledGraph().GetNodes().front().pipeline;
        if (frame == 0) firstPipeline = pipeline;
        CHECK(pipeline == firstPipeline);
        builder.Execute();

        const auto* pMapped = static_cast<const uint32_t*>(pOutput->Map());
        REQUIRE(pMapped != nullptr);
        CHECK(*pMapped == static_cast<uint32_t>(10 * (frame % 3 + 1)));
        pOutput->Unmap();
    }
}

TEST_CASE_METHOD(Muyo::GraphicsTestEnv, "RenderGraphBuilder: an imported binding can be re-pointed per execution",
                 "[RenderGraphBuilder][DescriptorHeap]")
{
    // #83's imported half and B2d-1's ring path: the caller imports a different output between
    // executions and does not Build again. The compiled node's static heap index for an imported
    // resource is empty; Execute resolves the current import and acquires a ring descriptor in the
    // execution's own slot, so the first frame keeps writing the first output while the second writes
    // the second. A Build-time binding would send both executions to the first output.
    VkRenderDevice* device = GetRendererDevice();
    if (!device->IsDescriptorHeapEnabled())
    {
        SKIP("descriptor heap not enabled on this device; B2d records the row as a gap, not a pass");
    }

    BufferResource* pInput = GetRenderResourceManager()->AllocateBuffer(
        "PerExecutionInput", sizeof(uint32_t),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
    BufferResource* pOutput0 = GetRenderResourceManager()->AllocateBuffer(
        "PerExecutionOutput0", sizeof(uint32_t),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
    BufferResource* pOutput1 = GetRenderResourceManager()->AllocateBuffer(
        "PerExecutionOutput1", sizeof(uint32_t),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
    REQUIRE(pInput != nullptr);
    REQUIRE(pOutput0 != nullptr);
    REQUIRE(pOutput1 != nullptr);
    const uint32_t inputValue = 42;
    pInput->SetData(&inputValue, sizeof(inputValue));
    const uint32_t zero = 0;
    pOutput0->SetData(&zero, sizeof(zero));
    pOutput1->SetData(&zero, sizeof(zero));

    // Two slots so the second execution is recorded and submitted while the first is in flight.
    RenderGraphBuilder builder(GetRendererGraphServices(), 2);
    builder.ImportResource("PerExecutionInput", pInput);
    builder.ImportResource("PerExecutionOutput", pOutput0);
    builder.AddNode(RenderGraphNodeCreateInfo{.nodeName = "PerExecutionCopy",
                                              .queueType = QueueType::COMPUTE,
                                              .resourceUses = {{.handle = ResourceHandle("PerExecutionInput"),
                                                                .io = ResourceIOType::READ,
                                                                .usage = ResourceUsage::STORAGE_BUFFER,
                                                                .kind = ResourceKind::BUFFER},
                                                               {.handle = ResourceHandle("PerExecutionOutput"),
                                                                .io = ResourceIOType::WRITE,
                                                                .usage = ResourceUsage::STORAGE_BUFFER,
                                                                .kind = ResourceKind::BUFFER}},
                                              .shaderNames = {"copyBuffer.comp.heap"},
                                              .execute = [](RenderGraphNodeContext& ctx)
                                              {
                                                  const std::optional<uint32_t> input = ctx.GetHeapIndex(
                                                      "PerExecutionInput", ResourceUsage::STORAGE_BUFFER);
                                                  const std::optional<uint32_t> output = ctx.GetHeapIndex(
                                                      "PerExecutionOutput", ResourceUsage::STORAGE_BUFFER);
                                                  REQUIRE(input.has_value());
                                                  REQUIRE(output.has_value());
                                                  struct Push
                                                  {
                                                      uint32_t byteCount;
                                                      uint32_t inputIndex;
                                                      uint32_t outputIndex;
                                                  };
                                                  const Push push{sizeof(uint32_t), *input, *output};
                                                  ctx.PushData(0, std::as_bytes(std::span{&push, 1}));
                                                  vkCmdDispatch(ctx.commandBuffer, 1, 1, 1);
                                              }});
    builder.Build();

    builder.Execute(RenderGraphExecuteInfo{});
    // No Build: re-point the imported handle and execute it again.
    builder.ImportResource("PerExecutionOutput", pOutput1);
    builder.Execute(RenderGraphExecuteInfo{});
    builder.WaitIdle();

    const auto readOutput = [](IGraphBuffer* pBuffer)
    {
        const auto* pMapped = static_cast<const uint32_t*>(pBuffer->Map());
        const uint32_t value = pMapped != nullptr ? *pMapped : 0;
        pBuffer->Unmap();
        return value;
    };
    CHECK(readOutput(pOutput0) == inputValue);
    CHECK(readOutput(pOutput1) == inputValue);
}

TEST_CASE_METHOD(Muyo::GraphicsTestEnv, "RenderGraphBuilder: a compute node uses the descriptor heap with no layout",
                 "[RenderGraphBuilder][DescriptorHeap]")
{
    VkRenderDevice* device = GetRendererDevice();
    if (!device->IsDescriptorHeapEnabled())
    {
        SKIP("descriptor heap not enabled on this device; B1b records the row as a gap, not a pass");
    }

    DescriptorHeapService heap;
    heap.Initialize(device);

    BufferResource* pInput = GetRenderResourceManager()->AllocateBuffer(
        "GraphHeapInput", sizeof(uint32_t),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
    BufferResource* pOutput = GetRenderResourceManager()->AllocateBuffer(
        "GraphHeapOutput", sizeof(uint32_t),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU);
    REQUIRE(pInput != nullptr);
    REQUIRE(pOutput != nullptr);
    const uint32_t inputValue = 41;
    pInput->SetData(&inputValue, sizeof(inputValue));
    const uint32_t outputValue = 0;
    pOutput->SetData(&outputValue, sizeof(outputValue));

    RenderGraphServices services{.device = device, .resourceAllocator = GetGraphAllocator(), .descriptorHeap = &heap};
    RenderGraphBuilder builder(services);
    builder.ImportResource("GraphHeapInput", pInput);
    builder.ImportResource("GraphHeapOutput", pOutput);

    RenderGraphNodeCreateInfo node{.nodeName = "HeapCopy",
                                   .queueType = QueueType::COMPUTE,
                                   .resourceUses =
                                       {
                                           {.handle = ResourceHandle("GraphHeapInput"),
                                            .io = ResourceIOType::READ,
                                            .usage = ResourceUsage::STORAGE_BUFFER,
                                            .kind = ResourceKind::BUFFER},
                                           {.handle = ResourceHandle("GraphHeapOutput"),
                                            .io = ResourceIOType::WRITE,
                                            .usage = ResourceUsage::STORAGE_BUFFER,
                                            .kind = ResourceKind::BUFFER},
                                       },
                                   .shaderNames = {"graphHeapCopy.comp.heap"},
                                   .execute = [](RenderGraphNodeContext& context)
                                   {
                                       struct Push
                                       {
                                           uint32_t inputIndex;
                                           uint32_t outputIndex;
                                       };
                                       const std::optional<uint32_t> inputIndex =
                                           context.GetHeapIndex("GraphHeapInput", ResourceUsage::STORAGE_BUFFER);
                                       const std::optional<uint32_t> outputIndex =
                                           context.GetHeapIndex("GraphHeapOutput", ResourceUsage::STORAGE_BUFFER);
                                       REQUIRE(inputIndex.has_value());
                                       REQUIRE(outputIndex.has_value());
                                       const Push push{*inputIndex, *outputIndex};
                                       RenderGraphRootSlice root = context.AllocateRoot(16, 8);
                                       REQUIRE(root.host != nullptr);
                                       CHECK(root.deviceAddress % 8 == 0);
                                       context.WriteRootIndex(root, 0, *inputIndex);
                                       context.FlushRoot();
                                       context.PushData(0, std::as_bytes(std::span{&push, 1}));
                                       vkCmdDispatch(context.commandBuffer, 1, 1, 1);
                                   }};

    builder.AddNode(node);
    builder.Build();
    builder.Execute();
    auto* pMapped = static_cast<const uint32_t*>(pOutput->Map());
    REQUIRE(pMapped != nullptr);
    CHECK(*pMapped == 42);
    pOutput->Unmap();

    // A heap node whose shader declares a push block but whose callback never pushes it is a named
    // record-time error, not an undefined read at dispatch (#226).
    RenderGraphBuilder badBuilder(services);
    badBuilder.ImportResource("GraphHeapInput", pInput);
    badBuilder.ImportResource("GraphHeapOutput", pOutput);
    RenderGraphNodeCreateInfo badNode = node;
    badNode.nodeName = "HeapCopyNoPush";
    badNode.execute = [](RenderGraphNodeContext&) {};
    badBuilder.AddNode(badNode);
    badBuilder.Build();
    bool bNamedCoverageError = false;
    try
    {
        badBuilder.Execute();
    }
    catch (const std::runtime_error& error)
    {
        bNamedCoverageError = std::string(error.what()).find("not covered by PushData") != std::string::npos;
    }
    CHECK(bNamedCoverageError);
}

TEST_CASE_METHOD(Muyo::GraphicsTestEnv, "RenderGraphBuilder: repeated builds reuse descriptor slots",
                 "[RenderGraphBuilder][DescriptorHeap]")
{
    // B2b-2. Build() acquires a static heap slot per resource use, and before the content cache every
    // build took two new slots. The buffer region has 256 static slots, so an unchanged graph exhausted
    // it after 128 builds - which is the per-frame Build case B2 exists to make cheap. The cache keys on
    // the descriptor's content, so 140 builds of the same declaration must stay at two slots.
    VkRenderDevice* device = GetRendererDevice();
    if (!device->IsDescriptorHeapEnabled())
    {
        SKIP("descriptor heap not enabled on this device; B2b-2 records the row as a gap, not a pass");
    }

    DescriptorHeapService heap;
    heap.Initialize(device);

    // Graph-owned, not imported: imported descriptors are bound per execution from the ring (B2d-1),
    // and this test is specifically the static content cache.
    RenderGraphBuilder builder(GetRendererGraphServices());
    builder.AddResource("BuildCacheInput", BufferResourceDesc{.count = 1,
                                                              .stride = sizeof(uint32_t),
                                                              .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                              .memoryProperties = GraphMemoryUsage::CpuToGpu,
                                                              .lifetime = ResourceLifetime::Persistent});
    builder.AddResource("BuildCacheOutput", BufferResourceDesc{.count = 1,
                                                               .stride = sizeof(uint32_t),
                                                               .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                               .memoryProperties = GraphMemoryUsage::CpuToGpu,
                                                               .lifetime = ResourceLifetime::Persistent});
    builder.AddNode(RenderGraphNodeCreateInfo{.nodeName = "BuildCacheCopy",
                                              .queueType = QueueType::COMPUTE,
                                              .resourceUses = {{.handle = ResourceHandle("BuildCacheInput"),
                                                                .io = ResourceIOType::READ,
                                                                .usage = ResourceUsage::STORAGE_BUFFER,
                                                                .kind = ResourceKind::BUFFER},
                                                               {.handle = ResourceHandle("BuildCacheOutput"),
                                                                .io = ResourceIOType::WRITE,
                                                                .usage = ResourceUsage::STORAGE_BUFFER,
                                                                .kind = ResourceKind::BUFFER}},
                                              .shaderNames = {"copyBuffer.comp.heap"},
                                              .execute = [](RenderGraphNodeContext&) {}});

    int nBuilt = 0;
    std::string failure;
    for (; nBuilt < 140; ++nBuilt)
    {
        try
        {
            builder.Build();
        }
        catch (const std::exception& error)
        {
            failure = error.what();
            break;
        }
    }
    INFO("build " << nBuilt << " failed: " << failure);
    CHECK(nBuilt == 140);
}

TEST_CASE_METHOD(Muyo::GraphicsTestEnv, "RenderGraphBuilder: a recreated resource releases its descriptor slots",
                 "[RenderGraphBuilder][DescriptorHeap]")
{
    // The other half of the cache: a graph-owned resource whose declaration changes is recreated by
    // B2a's path, and the slot that named the old resource must be released with it. Without the
    // release, a resize per frame leaks one buffer slot per frame and exhausts the 256-slot region.
    VkRenderDevice* device = GetRendererDevice();
    if (!device->IsDescriptorHeapEnabled())
    {
        SKIP("descriptor heap not enabled on this device; B2b-2 records the row as a gap, not a pass");
    }

    RenderGraphBuilder builder(GetRendererGraphServices());
    const auto declare = [&builder](uint64_t count)
    {
        builder.AddResource("RecreatedBuffer", BufferResourceDesc{.count = count,
                                                                  .stride = sizeof(uint32_t),
                                                                  .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                                           VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                                  .memoryProperties = GraphMemoryUsage::CpuToGpu,
                                                                  .lifetime = ResourceLifetime::Persistent});
    };
    declare(4);
    builder.AddNode(RenderGraphNodeCreateInfo{.nodeName = "RecreatedCopy",
                                              .queueType = QueueType::COMPUTE,
                                              .resourceUses = {{.handle = ResourceHandle("RecreatedBuffer"),
                                                                .io = ResourceIOType::READ,
                                                                .usage = ResourceUsage::STORAGE_BUFFER,
                                                                .kind = ResourceKind::BUFFER}},
                                              .shaderNames = {"copyBuffer.comp.heap"},
                                              .execute = [](RenderGraphNodeContext&) {}});

    int nBuilt = 0;
    std::string failure;
    for (; nBuilt < 300; ++nBuilt)
    {
        declare(4 + nBuilt);
        try
        {
            builder.Build();
        }
        catch (const std::exception& error)
        {
            failure = error.what();
            break;
        }
    }
    INFO("build " << nBuilt << " failed: " << failure);
    CHECK(nBuilt == 300);
}

TEST_CASE_METHOD(Muyo::GraphicsTestEnv, "RenderGraphBuilder: repeated builds reuse image descriptor slots",
                 "[RenderGraphBuilder][DescriptorHeap]")
{
    // The image half of the content key: view handle, format, extent/view type, subresources and layout.
    // The image region has 256 static slots, so 300 builds of one unchanged storage image would exhaust
    // it without the cache.
    VkRenderDevice* device = GetRendererDevice();
    if (!device->IsDescriptorHeapEnabled())
    {
        SKIP("descriptor heap not enabled on this device; B2b-2 records the row as a gap, not a pass");
    }

    RenderGraphBuilder builder(GetRendererGraphServices());
    builder.AddResource("BuildCacheImage",
                        ImageResourceDesc{.format = VK_FORMAT_R8G8B8A8_UNORM,
                                          .extent = {16, 16},
                                          .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                          .lifetime = ResourceLifetime::Persistent});
    builder.AddNode(RenderGraphNodeCreateInfo{.nodeName = "BuildCacheFill",
                                              .queueType = QueueType::COMPUTE,
                                              .resourceUses = {{.handle = ResourceHandle("BuildCacheImage"),
                                                                .io = ResourceIOType::READ_WRITE,
                                                                .usage = ResourceUsage::STORAGE_IMAGE,
                                                                .kind = ResourceKind::IMAGE}},
                                              .shaderNames = {"testFillColor.comp.heap"},
                                              .execute = [](RenderGraphNodeContext&) {}});

    int nBuilt = 0;
    std::string failure;
    for (; nBuilt < 300; ++nBuilt)
    {
        try
        {
            builder.Build();
        }
        catch (const std::exception& error)
        {
            failure = error.what();
            break;
        }
    }
    INFO("build " << nBuilt << " failed: " << failure);
    CHECK(nBuilt == 300);
}

TEST_CASE_METHOD(GraphicsTestEnv, "RenderGraphNodeContext::PushData names its throws",
                 "[RenderGraphBuilder][DescriptorHeap]")
{
    RenderGraphNodeContext context{
        .queueType = QueueType::COMPUTE,
    };
    const uint32_t words[2]{0, 0};
    CHECK_THROWS_WITH(context.PushData(0, std::as_bytes(std::span{words})),
                      "RenderGraphNodeContext::PushData: the node is not a descriptor-heap node");

    DescriptorHeapService heap;
    context.descriptorHeap = &heap;
    context.maxPushDataSize = 8;
    CHECK_THROWS_WITH(context.PushData(8, std::as_bytes(std::span{words})),
                      "RenderGraphNodeContext::PushData: offset + size exceeds maxPushDataSize");
}
