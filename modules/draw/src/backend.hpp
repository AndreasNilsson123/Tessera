// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// The inside of tdraw: what a device does, as a small C++ interface. The OpenGL device and the fake device
// implement it; everything that is the same for both (validation, handles, command lists, fallbacks,
// rebuilding after a lost context) is in tdraw.cpp and runs once.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "tdraw/tdraw.h"

namespace tessera::draw {

struct BufferParams {
    uint32_t size, usage, flags;
    const void* data; // `size` bytes or null
};

struct PipelineParams {
    uint32_t vertexShader, fragmentShader; // backend ids
    std::vector<TdrawVertexAttribute> attributes;
    std::vector<TdrawVertexBinding> bindings;
    std::vector<std::pair<std::string, uint32_t>> uniformBlocks; // name, binding
    uint32_t topology, cullMode, frontFace, depthCompare, depthWrite, blendEnable;
    uint32_t srcColor, dstColor, colorOp, srcAlpha, dstAlpha, alphaOp;
};

// All ids are non-zero; 0 means "none". Create functions return a result code and, on failure, a message for
// tdrawGetLastErrorMessage in `err`.
class Backend {
  public:
    virtual ~Backend() = default;

    // Fills `caps` from the device (disableFeatures already applied by the caller afterwards).
    virtual TdrawResult init(const TdrawDeviceDesc& desc, TdrawCaps& caps, std::string& err) = 0;
    // A new context is current: forget every id (the old objects are not deleted, they belong to the old
    // context) and report the new capabilities.
    virtual TdrawResult rebuild(TdrawCaps& caps, std::string& err) = 0;
    // The device is going away. canDelete: the context the ids belong to is still current.
    virtual void shutdown(bool canDelete) = 0;

    virtual TdrawResult createBuffer(const BufferParams& p, uint32_t& id, std::string& err) = 0;
    virtual TdrawResult updateBuffer(uint32_t id, uint32_t offset, const void* data, uint32_t size) = 0;
    virtual void destroyBuffer(uint32_t id) = 0;
    virtual TdrawResult createShader(uint32_t stage, const std::string& source, uint32_t& id,
                                     std::string& err) = 0;
    virtual void destroyShader(uint32_t id) = 0;
    virtual TdrawResult createPipeline(const PipelineParams& p, uint32_t& id, std::string& err) = 0;
    virtual void destroyPipeline(uint32_t id) = 0;

    // Executing a command list: the state is the backend's between begin and end.
    virtual void beginSubmit() = 0;
    virtual void bindPipeline(uint32_t id) = 0;
    virtual void setViewport(int32_t x, int32_t y, uint32_t w, uint32_t h) = 0;
    virtual void clear(uint32_t flags, const float rgba[4], float depth) = 0;
    virtual void bindVertexBuffer(uint32_t slot, uint32_t id, uint32_t offset) = 0;
    virtual void bindIndexBuffer(uint32_t id, uint32_t offset, uint32_t indexType) = 0;
    virtual void bindUniformBuffer(uint32_t binding, uint32_t id, uint32_t offset, uint32_t size) = 0;
    virtual void draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex,
                      uint32_t firstInstance) = 0;
    virtual void drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex,
                             int32_t baseVertex, uint32_t firstInstance) = 0;
    virtual TdrawResult endSubmit(std::string& err) = 0; // the driver's verdict on everything since begin
    virtual TdrawResult readPixels(int32_t x, int32_t y, uint32_t w, uint32_t h, uint8_t* out,
                                   std::string& err) = 0;

    // The fake device only.
    virtual std::string* log() {
        return nullptr;
    }
};

std::unique_ptr<Backend> makeFakeBackend();
std::unique_ptr<Backend> makeGlBackend();

} // namespace tessera::draw
