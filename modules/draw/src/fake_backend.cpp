// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// The fake device: no GPU, no context. It writes every call the shared code makes to a log, one line per
// call, so a test can say exactly what a device would have been asked to do (and in what order) for any
// capability set.
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "backend.hpp"

namespace tessera::draw {
namespace {

class FakeBackend final : public Backend {
  public:
    TdrawResult init(const TdrawDeviceDesc& desc, TdrawCaps& caps, std::string&) override {
        caps = TdrawCaps{};
        caps.structSize = sizeof(TdrawCaps);
        caps.api = TDRAW_API_FAKE;
        caps.versionMajor = 4;
        caps.versionMinor = 6;
        caps.features = TDRAW_FEATURES_KNOWN;
        caps.maxVertexAttributes = 16;
        caps.maxUniformBindings = 16;
        if (desc.fakeCaps != nullptr) { // the caller's capabilities, as far as its structSize reaches
            TdrawCaps c{};
            std::memcpy(&c, desc.fakeCaps, std::min<size_t>(desc.fakeCaps->structSize, sizeof(c)));
            c.structSize = sizeof(TdrawCaps);
            c.api = TDRAW_API_FAKE;
            caps = c;
        }
        caps_ = caps;
        return TDRAW_OK;
    }
    TdrawResult rebuild(TdrawCaps& caps, std::string&) override {
        caps = caps_;
        put("rebuild");
        return TDRAW_OK;
    }
    void shutdown(bool) override {}

    TdrawResult createBuffer(const BufferParams& p, uint32_t& id, std::string&) override {
        id = ++next_;
        put("create_buffer %u size=%u usage=%u data=%d", id, p.size, p.usage, p.data != nullptr ? 1 : 0);
        return TDRAW_OK;
    }
    TdrawResult updateBuffer(uint32_t id, uint32_t offset, const void*, uint32_t size) override {
        put("update_buffer %u offset=%u size=%u", id, offset, size);
        return TDRAW_OK;
    }
    void destroyBuffer(uint32_t id) override {
        put("destroy_buffer %u", id);
    }
    TdrawResult createShader(uint32_t stage, const std::string& source, uint32_t& id,
                             std::string& err) override {
        if (source.find("#error") != std::string::npos) { // a shader that cannot compile, for the error path
            err = "fake shader compiler: #error in the source";
            return TDRAW_ERROR_SHADER_COMPILE;
        }
        id = ++next_;
        put("create_shader %u stage=%u", id, stage);
        return TDRAW_OK;
    }
    void destroyShader(uint32_t id) override {
        put("destroy_shader %u", id);
    }
    TdrawResult createPipeline(const PipelineParams& p, uint32_t& id, std::string&) override {
        id = ++next_;
        put("create_pipeline %u vs=%u fs=%u attrs=%zu bindings=%zu blocks=%zu", id, p.vertexShader,
            p.fragmentShader, p.attributes.size(), p.bindings.size(), p.uniformBlocks.size());
        return TDRAW_OK;
    }
    void destroyPipeline(uint32_t id) override {
        put("destroy_pipeline %u", id);
    }

    void beginSubmit() override {
        put("begin");
    }
    void bindPipeline(uint32_t id) override {
        put("bind_pipeline %u", id);
    }
    void setViewport(int32_t x, int32_t y, uint32_t w, uint32_t h) override {
        put("viewport %d %d %u %u", x, y, w, h);
    }
    void clear(uint32_t flags, const float rgba[4], float depth) override {
        put("clear flags=%u color=%.2f,%.2f,%.2f,%.2f depth=%.2f", flags, static_cast<double>(rgba[0]),
            static_cast<double>(rgba[1]), static_cast<double>(rgba[2]), static_cast<double>(rgba[3]),
            static_cast<double>(depth));
    }
    void bindVertexBuffer(uint32_t slot, uint32_t id, uint32_t offset) override {
        put("bind_vertex_buffer slot=%u buffer=%u offset=%u", slot, id, offset);
    }
    void bindIndexBuffer(uint32_t id, uint32_t offset, uint32_t type) override {
        put("bind_index_buffer buffer=%u offset=%u type=%u", id, offset, type);
    }
    void bindUniformBuffer(uint32_t binding, uint32_t id, uint32_t offset, uint32_t size) override {
        put("bind_uniform_buffer binding=%u buffer=%u offset=%u size=%u", binding, id, offset, size);
    }
    void draw(uint32_t vc, uint32_t ic, uint32_t fv, uint32_t fi) override {
        put("draw %u %u %u %u", vc, ic, fv, fi);
    }
    void drawIndexed(uint32_t count, uint32_t ic, uint32_t first, int32_t baseVertex, uint32_t fi) override {
        put("draw_indexed %u %u %u %d %u", count, ic, first, baseVertex, fi);
    }
    TdrawResult endSubmit(std::string&) override {
        put("end");
        return TDRAW_OK;
    }
    TdrawResult readPixels(int32_t, int32_t, uint32_t, uint32_t, uint8_t*, std::string& err) override {
        err = "the fake device has no pixels";
        return TDRAW_ERROR_UNSUPPORTED;
    }
    std::string* log() override {
        return &log_;
    }

  private:
    void put(const char* fmt, ...) {
        char line[256];
        va_list ap;
        va_start(ap, fmt);
        std::vsnprintf(line, sizeof(line), fmt, ap);
        va_end(ap);
        log_ += line;
        log_ += '\n';
    }
    uint32_t next_ = 0;
    TdrawCaps caps_{};
    std::string log_;
};

} // namespace

std::unique_ptr<Backend> makeFakeBackend() {
    return std::make_unique<FakeBackend>();
}

} // namespace tessera::draw
