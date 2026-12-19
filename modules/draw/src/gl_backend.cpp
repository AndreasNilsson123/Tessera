// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Tessera contributors
// The OpenGL / OpenGL ES device (3.3 core or ES 3.0 and up). Functions come from tesseraGetProcAddress, so
// the library links no GL and includes no GL header: the few constants it needs are written out below. Vertex
// state is set at draw time from the pipeline's layout and the buffers bound, which is what lets the shared
// code move buffer offsets to emulate a base vertex or a first instance.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <type_traits>
#include <unordered_map>

#include "backend.hpp"

#if defined(_WIN32)
#define TDRAW_GL_CALL __stdcall
#else
#define TDRAW_GL_CALL
#endif

namespace tessera::draw {
namespace {

using GLenum = unsigned;
using GLuint = unsigned;
using GLint = int;
using GLsizei = int;
using GLboolean = unsigned char;
using GLfloat = float;
using GLdouble = double;
using GLchar = char;
using GLbitfield = unsigned;
using GLsizeiptr = std::ptrdiff_t;
using GLintptr = std::ptrdiff_t;

constexpr GLenum GL_NO_ERROR_ = 0, GL_VERSION_ = 0x1F02, GL_ARRAY_BUFFER_ = 0x8892,
                 GL_ELEMENT_ARRAY_BUFFER_ = 0x8893, GL_UNIFORM_BUFFER_ = 0x8A11, GL_STATIC_DRAW_ = 0x88E4,
                 GL_DYNAMIC_DRAW_ = 0x88E8, GL_VERTEX_SHADER_ = 0x8B31, GL_FRAGMENT_SHADER_ = 0x8B30,
                 GL_COMPILE_STATUS_ = 0x8B81, GL_LINK_STATUS_ = 0x8B82, GL_INFO_LOG_LENGTH_ = 0x8B84,
                 GL_FLOAT_ = 0x1406, GL_UNSIGNED_BYTE_ = 0x1401, GL_UNSIGNED_SHORT_ = 0x1403,
                 GL_UNSIGNED_INT_ = 0x1405, GL_CULL_FACE_ = 0x0B44, GL_DEPTH_TEST_ = 0x0B71,
                 GL_BLEND_ = 0x0BE2, GL_COLOR_BUFFER_BIT_ = 0x4000, GL_DEPTH_BUFFER_BIT_ = 0x0100,
                 GL_RGBA_ = 0x1908, GL_MAX_VERTEX_ATTRIBS_ = 0x8869, GL_MAX_UNIFORM_BUFFER_BINDINGS_ = 0x8A2F,
                 GL_PACK_ALIGNMENT_ = 0x0D05;
constexpr GLuint GL_INVALID_INDEX_ = 0xFFFFFFFFu;
constexpr uint32_t kMaxSlots = 32;

// One function per line reads better than what the formatter makes of a long macro.
// clang-format off
#define TDRAW_GL_FUNCTIONS(X)                                                                                \
    X(const unsigned char*, GetString, (GLenum))                                                             \
    X(GLenum, GetError, ())                                                                                  \
    X(void, GetIntegerv, (GLenum, GLint*)) X(void, GenBuffers, (GLsizei, GLuint*)) X(                        \
        void, DeleteBuffers, (GLsizei, const GLuint*)) X(void, BindBuffer, (GLenum, GLuint))                 \
        X(void, BufferData, (GLenum, GLsizeiptr, const void*, GLenum)) X(                                    \
            void, BufferSubData, (GLenum, GLintptr, GLsizeiptr, const void*))                                \
            X(void, BindBufferRange, (GLenum, GLuint, GLuint, GLintptr, GLsizeiptr)) X(                      \
                GLuint, CreateShader, (GLenum)) X(void, ShaderSource,                                        \
                                                  (GLuint, GLsizei, const GLchar* const*, const GLint*))     \
                X(void, CompileShader, (GLuint)) X(void, GetShaderiv, (GLuint, GLenum, GLint*)) X(           \
                    void,                                                                                    \
                    GetShaderInfoLog,                                                                        \
                    (GLuint, GLsizei, GLsizei*, GLchar*)) X(void, DeleteShader, (GLuint))                    \
                    X(GLuint, CreateProgram, ()) X(void, AttachShader, (GLuint, GLuint))                     \
                        X(void, LinkProgram, (GLuint)) X(void, GetProgramiv, (GLuint, GLenum, GLint*)) X(    \
                            void,                                                                            \
                            GetProgramInfoLog,                                                               \
                            (GLuint, GLsizei, GLsizei*, GLchar*)) X(void, DeleteProgram, (GLuint))           \
                            X(void, UseProgram,                                                              \
                              (GLuint)) X(GLuint, GetUniformBlockIndex, (GLuint, const GLchar*))             \
                                X(void, UniformBlockBinding, (GLuint, GLuint, GLuint)) X(                    \
                                    void,                                                                    \
                                    GenVertexArrays, (GLsizei, GLuint*)) X(void, BindVertexArray, (GLuint))  \
                                    X(void, EnableVertexAttribArray,                                         \
                                      (GLuint)) X(void, DisableVertexAttribArray, (GLuint))                  \
                                        X(void, VertexAttribPointer,                                         \
                                          (GLuint, GLint, GLenum, GLboolean, GLsizei,                        \
                                           const void*)) X(void, VertexAttribDivisor, (GLuint, GLuint))      \
                                            X(void, DrawArrays, (GLenum, GLint, GLsizei)) X(                 \
                                                void,                                                        \
                                                DrawArraysInstanced,                                         \
                                                (GLenum, GLint, GLsizei,                                     \
                                                 GLsizei)) X(void, DrawElements,                             \
                                                             (GLenum, GLsizei, GLenum, const void*))         \
                                                X(void, DrawElementsInstanced,                               \
                                                  (GLenum, GLsizei, GLenum, const void*,                     \
                                                   GLsizei)) X(void, Viewport,                               \
                                                               (GLint, GLint, GLsizei, GLsizei))             \
                                                    X(void, Clear, (GLbitfield)) X(                          \
                                                        void,                                                \
                                                        ClearColor,                                          \
                                                        (GLfloat, GLfloat, GLfloat, GLfloat))                \
                                                        X(void, Enable, (GLenum)) X(void, Disable, (GLenum)) \
                                                            X(void, CullFace,                                \
                                                              (GLenum)) X(void, FrontFace, (GLenum))         \
                                                                X(void, DepthFunc,                           \
                                                                  (GLenum)) X(void, DepthMask, (GLboolean))  \
                                                                    X(void, BlendFuncSeparate,               \
                                                                      (GLenum, GLenum, GLenum, GLenum))      \
                                                                        X(void, BlendEquationSeparate,       \
                                                                          (GLenum, GLenum))                  \
                                                                            X(void, PixelStorei,             \
                                                                              (GLenum, GLint))               \
                                                                                X(void, ReadPixels,          \
                                                                                  (GLint, GLint, GLsizei,    \
                                                                                   GLsizei, GLenum, GLenum,  \
                                                                                   void*))
// Not in every version; the features that need them are reported only when they resolved.
#define TDRAW_GL_OPTIONAL(X)                                                                                 \
    X(void, ClearDepthf, (GLfloat))                                                                          \
    X(void, ClearDepth, (GLdouble))                                                                          \
    X(void, DeleteVertexArrays, (GLsizei, const GLuint*))                                                    \
        X(void, DrawElementsInstancedBaseVertex, (GLenum, GLsizei, GLenum, const void*, GLsizei, GLint))     \
            X(void, DrawArraysInstancedBaseInstance, (GLenum, GLint, GLsizei, GLsizei, GLuint))              \
                X(void, DrawElementsInstancedBaseVertexBaseInstance,                                         \
                  (GLenum, GLsizei, GLenum, const void*, GLsizei, GLint, GLuint))
// clang-format on

struct Gl {
#define X(ret, name, args) ret(TDRAW_GL_CALL* name) args = nullptr;
    TDRAW_GL_FUNCTIONS(X)
    TDRAW_GL_OPTIONAL(X)
#undef X
};

GLenum compareFunc(uint32_t c) {
    static const GLenum t[] = {0, 0x0201, 0x0203, 0x0204, 0x0206, 0x0202, 0x0205, 0x0207, 0x0200};
    return c < 9 ? t[c] : 0x0207;
}
GLenum blendFactor(uint32_t f) {
    static const GLenum t[] = {0, 1, 0x0302, 0x0303, 0x0304, 0x0305, 0x0300, 0x0306};
    return f < 8 ? t[f] : 1;
}
GLenum blendOp(uint32_t o) {
    static const GLenum t[] = {0x8006, 0x800A, 0x800B};
    return o < 3 ? t[o] : 0x8006;
}
GLenum topology(uint32_t t) {
    static const GLenum m[] = {4, 5, 1, 3, 0}; // triangles, strip, lines, line strip, points
    return t < 5 ? m[t] : 4;
}
struct FormatInfo {
    GLint components;
    GLenum type;
    GLboolean normalized;
};
FormatInfo formatInfo(uint32_t f) {
    switch (f) {
    case TDRAW_FORMAT_R32_FLOAT:
        return {1, GL_FLOAT_, 0};
    case TDRAW_FORMAT_RG32_FLOAT:
        return {2, GL_FLOAT_, 0};
    case TDRAW_FORMAT_RGB32_FLOAT:
        return {3, GL_FLOAT_, 0};
    case TDRAW_FORMAT_RGBA32_FLOAT:
        return {4, GL_FLOAT_, 0};
    default:
        return {4, GL_UNSIGNED_BYTE_, 1}; // TDRAW_FORMAT_RGBA8_UNORM
    }
}

struct GlPipeline {
    GLuint program = 0;
    PipelineParams p;
};

class GlBackend final : public Backend {
  public:
    TdrawResult init(const TdrawDeviceDesc&, TdrawCaps& caps, std::string& err) override {
        return setup(caps, err);
    }
    TdrawResult rebuild(TdrawCaps& caps, std::string& err) override {
        pipelines_.clear(); // the old objects belong to the old context: not ours to delete any more
        return setup(caps, err);
    }
    void shutdown(bool canDelete) override {
        if (canDelete && gl_.DeleteBuffers != nullptr) {
            for (auto& kv : pipelines_)
                gl_.DeleteProgram(kv.second.program);
            if (vao_ != 0 && gl_.DeleteVertexArrays != nullptr) {
                gl_.BindVertexArray(0);
                gl_.DeleteVertexArrays(1, &vao_);
            }
        }
        vao_ = 0;
        pipelines_.clear();
    }

    TdrawResult createBuffer(const BufferParams& p, uint32_t& id, std::string& err) override {
        GLuint b = 0;
        gl_.GenBuffers(1, &b);
        gl_.BindBuffer(GL_ARRAY_BUFFER_, b);
        gl_.BufferData(GL_ARRAY_BUFFER_, static_cast<GLsizeiptr>(p.size), p.data,
                       (p.flags & TDRAW_BUFFER_DYNAMIC) ? GL_DYNAMIC_DRAW_ : GL_STATIC_DRAW_);
        gl_.BindBuffer(GL_ARRAY_BUFFER_, 0);
        if (b == 0 || gl_.GetError() != GL_NO_ERROR_) {
            err = "glBufferData failed (out of memory?)";
            if (b != 0)
                gl_.DeleteBuffers(1, &b);
            return TDRAW_ERROR_DEVICE;
        }
        id = b;
        return TDRAW_OK;
    }
    TdrawResult updateBuffer(uint32_t id, uint32_t offset, const void* data, uint32_t size) override {
        gl_.BindBuffer(GL_ARRAY_BUFFER_, id);
        gl_.BufferSubData(GL_ARRAY_BUFFER_, static_cast<GLintptr>(offset), static_cast<GLsizeiptr>(size),
                          data);
        gl_.BindBuffer(GL_ARRAY_BUFFER_, 0);
        return gl_.GetError() == GL_NO_ERROR_ ? TDRAW_OK : TDRAW_ERROR_DEVICE;
    }
    void destroyBuffer(uint32_t id) override {
        const GLuint b = id;
        gl_.DeleteBuffers(1, &b);
    }

    TdrawResult createShader(uint32_t stage, const std::string& source, uint32_t& id,
                             std::string& err) override {
        const GLuint s =
            gl_.CreateShader(stage == TDRAW_SHADER_VERTEX ? GL_VERTEX_SHADER_ : GL_FRAGMENT_SHADER_);
        if (s == 0) {
            err = "glCreateShader failed";
            return TDRAW_ERROR_DEVICE;
        }
        const GLchar* src = source.c_str();
        const GLint len = static_cast<GLint>(source.size());
        gl_.ShaderSource(s, 1, &src, &len);
        gl_.CompileShader(s);
        GLint ok = 0;
        gl_.GetShaderiv(s, GL_COMPILE_STATUS_, &ok);
        if (!ok) {
            err = std::string(stage == TDRAW_SHADER_VERTEX ? "vertex" : "fragment") +
                  " shader: " + shaderLog(s);
            gl_.DeleteShader(s);
            return TDRAW_ERROR_SHADER_COMPILE;
        }
        id = s;
        return TDRAW_OK;
    }
    void destroyShader(uint32_t id) override {
        gl_.DeleteShader(id);
    }

    TdrawResult createPipeline(const PipelineParams& p, uint32_t& id, std::string& err) override {
        const GLuint prog = gl_.CreateProgram();
        gl_.AttachShader(prog, p.vertexShader);
        gl_.AttachShader(prog, p.fragmentShader);
        gl_.LinkProgram(prog);
        GLint ok = 0;
        gl_.GetProgramiv(prog, GL_LINK_STATUS_, &ok);
        if (!ok) {
            err = std::string("program link: ") + programLog(prog);
            gl_.DeleteProgram(prog);
            return TDRAW_ERROR_SHADER_COMPILE;
        }
        for (const auto& blk : p.uniformBlocks) {
            const GLuint index = gl_.GetUniformBlockIndex(prog, blk.first.c_str());
            if (index == GL_INVALID_INDEX_) {
                err = "the program has no uniform block named '" + blk.first + "'";
                gl_.DeleteProgram(prog);
                return TDRAW_ERROR_INVALID_ARGUMENT;
            }
            gl_.UniformBlockBinding(prog, index, blk.second);
        }
        GlPipeline gp;
        gp.program = prog;
        gp.p = p;
        pipelines_[prog] = std::move(gp);
        id = prog;
        return TDRAW_OK;
    }
    void destroyPipeline(uint32_t id) override {
        pipelines_.erase(id);
        gl_.DeleteProgram(id);
    }

    void beginSubmit() override {
        gl_.BindVertexArray(vao_);
        cur_ = nullptr;
        for (auto& v : vb_)
            v = {};
        ib_ = {};
    }
    void bindPipeline(uint32_t id) override {
        const auto it = pipelines_.find(id);
        if (it == pipelines_.end())
            return;
        cur_ = &it->second;
        const PipelineParams& p = cur_->p;
        gl_.UseProgram(cur_->program);
        if (p.cullMode == TDRAW_CULL_NONE) {
            gl_.Disable(GL_CULL_FACE_);
        } else {
            gl_.Enable(GL_CULL_FACE_);
            gl_.CullFace(p.cullMode == TDRAW_CULL_BACK ? 0x0405 : 0x0404);
        }
        gl_.FrontFace(p.frontFace == TDRAW_FRONT_CW ? 0x0900 : 0x0901);
        if (p.depthCompare == TDRAW_COMPARE_OFF) {
            gl_.Disable(GL_DEPTH_TEST_);
        } else {
            gl_.Enable(GL_DEPTH_TEST_);
            gl_.DepthFunc(compareFunc(p.depthCompare));
        }
        gl_.DepthMask(p.depthWrite ? 1 : 0);
        if (p.blendEnable) {
            gl_.Enable(GL_BLEND_);
            gl_.BlendFuncSeparate(blendFactor(p.srcColor), blendFactor(p.dstColor), blendFactor(p.srcAlpha),
                                  blendFactor(p.dstAlpha));
            gl_.BlendEquationSeparate(blendOp(p.colorOp), blendOp(p.alphaOp));
        } else {
            gl_.Disable(GL_BLEND_);
        }
    }
    void setViewport(int32_t x, int32_t y, uint32_t w, uint32_t h) override {
        gl_.Viewport(x, y, static_cast<GLsizei>(w), static_cast<GLsizei>(h));
    }
    void clear(uint32_t flags, const float rgba[4], float depth) override {
        GLbitfield mask = 0;
        if (flags & TDRAW_CLEAR_COLOR) {
            gl_.ClearColor(rgba[0], rgba[1], rgba[2], rgba[3]);
            mask |= GL_COLOR_BUFFER_BIT_;
        }
        if (flags & TDRAW_CLEAR_DEPTH) {
            if (gl_.ClearDepthf != nullptr)
                gl_.ClearDepthf(depth);
            else if (gl_.ClearDepth != nullptr)
                gl_.ClearDepth(static_cast<GLdouble>(depth));
            gl_.DepthMask(
                1); // a clear honours the depth mask, so open it for the clear and put the pipeline's back
            mask |= GL_DEPTH_BUFFER_BIT_;
        }
        gl_.Clear(mask);
        if (cur_ != nullptr)
            gl_.DepthMask(cur_->p.depthWrite ? 1 : 0);
    }
    void bindVertexBuffer(uint32_t slot, uint32_t id, uint32_t offset) override {
        if (slot < kMaxSlots)
            vb_[slot] = {id, offset};
    }
    void bindIndexBuffer(uint32_t id, uint32_t offset, uint32_t type) override {
        ib_ = {id, offset, type};
    }
    void bindUniformBuffer(uint32_t binding, uint32_t id, uint32_t offset, uint32_t size) override {
        gl_.BindBufferRange(GL_UNIFORM_BUFFER_, binding, id, static_cast<GLintptr>(offset),
                            static_cast<GLsizeiptr>(size));
    }
    void draw(uint32_t vertexCount, uint32_t instanceCount, uint32_t firstVertex,
              uint32_t firstInstance) override {
        if (cur_ == nullptr)
            return;
        applyVertexState();
        const GLenum mode = topology(cur_->p.topology);
        if (firstInstance != 0 && gl_.DrawArraysInstancedBaseInstance != nullptr)
            gl_.DrawArraysInstancedBaseInstance(mode, static_cast<GLint>(firstVertex),
                                                static_cast<GLsizei>(vertexCount),
                                                static_cast<GLsizei>(instanceCount), firstInstance);
        else if (instanceCount != 1)
            gl_.DrawArraysInstanced(mode, static_cast<GLint>(firstVertex), static_cast<GLsizei>(vertexCount),
                                    static_cast<GLsizei>(instanceCount));
        else
            gl_.DrawArrays(mode, static_cast<GLint>(firstVertex), static_cast<GLsizei>(vertexCount));
    }
    void drawIndexed(uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex, int32_t baseVertex,
                     uint32_t firstInstance) override {
        if (cur_ == nullptr)
            return;
        applyVertexState();
        gl_.BindBuffer(GL_ELEMENT_ARRAY_BUFFER_, ib_.id);
        const bool u32 = ib_.type == TDRAW_INDEX_U32;
        const GLenum type = u32 ? GL_UNSIGNED_INT_ : GL_UNSIGNED_SHORT_;
        const uintptr_t at =
            static_cast<uintptr_t>(ib_.offset) + static_cast<uintptr_t>(firstIndex) * (u32 ? 4u : 2u);
        const void* ptr = reinterpret_cast<const void*>(at);
        const GLenum mode = topology(cur_->p.topology);
        const GLsizei n = static_cast<GLsizei>(indexCount), inst = static_cast<GLsizei>(instanceCount);
        if (firstInstance != 0 && gl_.DrawElementsInstancedBaseVertexBaseInstance != nullptr)
            gl_.DrawElementsInstancedBaseVertexBaseInstance(mode, n, type, ptr, inst, baseVertex,
                                                            firstInstance);
        else if (baseVertex != 0 && gl_.DrawElementsInstancedBaseVertex != nullptr)
            gl_.DrawElementsInstancedBaseVertex(mode, n, type, ptr, inst, baseVertex);
        else if (instanceCount != 1)
            gl_.DrawElementsInstanced(mode, n, type, ptr, inst);
        else
            gl_.DrawElements(mode, n, type, ptr);
    }
    TdrawResult endSubmit(std::string& err) override {
        GLenum e = gl_.GetError();
        if (e == GL_NO_ERROR_)
            return TDRAW_OK;
        for (int i = 0; i < 8 && gl_.GetError() != GL_NO_ERROR_; ++i) {
        } // the first error is the news; drain the rest
        char buf[64];
        std::snprintf(buf, sizeof(buf), "the driver reported GL error 0x%04X", e);
        err = buf;
        return TDRAW_ERROR_DEVICE;
    }
    TdrawResult readPixels(int32_t x, int32_t y, uint32_t w, uint32_t h, uint8_t* out,
                           std::string& err) override {
        gl_.PixelStorei(GL_PACK_ALIGNMENT_, 1);
        gl_.ReadPixels(x, y, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGBA_, GL_UNSIGNED_BYTE_,
                       out);
        const GLenum e = gl_.GetError();
        if (e == GL_NO_ERROR_)
            return TDRAW_OK;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "glReadPixels: GL error 0x%04X", e);
        err = buf;
        return TDRAW_ERROR_DEVICE;
    }

  private:
    struct Bound {
        uint32_t id = 0, offset = 0;
    };
    struct Index {
        uint32_t id = 0, offset = 0, type = 0;
    };

    TdrawResult setup(TdrawCaps& caps, std::string& err) {
        if (tesseraGetCurrentContext() == TESSERA_NULL_HANDLE) {
            err = "no Tessera context is current on this thread (make one current with tesseraMakeCurrent)";
            return TDRAW_ERROR_NO_CONTEXT;
        }
        Gl g;
        bool ok = true;
        const char* missing = nullptr;
        auto load = [&](auto& fn, const char* name, bool required) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(tesseraGetProcAddress(name));
            if (required && fn == nullptr && ok) {
                ok = false;
                missing = name;
            }
        };
#define X(ret, name, args) load(g.name, "gl" #name, true);
        TDRAW_GL_FUNCTIONS(X)
#undef X
#define X(ret, name, args) load(g.name, "gl" #name, false);
        TDRAW_GL_OPTIONAL(X)
#undef X
        if (!ok) {
            err = std::string("the driver does not provide ") + missing +
                  " (needs OpenGL 3.3 or OpenGL ES 3.0)";
            return g.GetString == nullptr ? TDRAW_ERROR_NO_CONTEXT : TDRAW_ERROR_UNSUPPORTED;
        }
        const unsigned char* v = g.GetString(GL_VERSION_);
        if (v == nullptr) {
            err = "no OpenGL context is current on this thread";
            return TDRAW_ERROR_NO_CONTEXT;
        }
        const char* s = reinterpret_cast<const char*>(v);
        bool gles = false;
        if (std::strncmp(s, "OpenGL ES ", 10) == 0) {
            gles = true;
            s += 10;
            if (std::strncmp(s, "GLSL ", 5) == 0) // a very old header form
                s += 5;
        }
        char* end = nullptr;
        const long majorL = std::strtol(s, &end, 10);
        const bool dot = end != s && *end == '.';
        const long minorL = dot ? std::strtol(end + 1, &end, 10) : 0;
        const int major = static_cast<int>(majorL), minor = static_cast<int>(minorL);
        if (!dot) {
            err = std::string("cannot read the OpenGL version '") + reinterpret_cast<const char*>(v) + "'";
            return TDRAW_ERROR_UNSUPPORTED;
        }
        if (gles ? major < 3 : (major < 3 || (major == 3 && minor < 3))) {
            err = std::string("OpenGL ") + (gles ? "ES " : "") + std::to_string(major) + "." +
                  std::to_string(minor) + " is too old (needs OpenGL 3.3 or OpenGL ES 3.0)";
            return TDRAW_ERROR_UNSUPPORTED;
        }
        gl_ = g;
        caps = TdrawCaps{};
        caps.structSize = sizeof(TdrawCaps);
        caps.api = gles ? TDRAW_API_GLES : TDRAW_API_GL;
        caps.versionMajor = static_cast<uint32_t>(major);
        caps.versionMinor = static_cast<uint32_t>(minor);
        caps.features = TDRAW_FEATURE_INSTANCING | TDRAW_FEATURE_INDEX_U32 | TDRAW_FEATURE_UNIFORM_BUFFER;
        const bool baseVertex = gl_.DrawElementsInstancedBaseVertex != nullptr &&
                                (gles ? (major > 3 || minor >= 2) : true); // GL 3.2 is below our minimum
        if (baseVertex)
            caps.features |= TDRAW_FEATURE_BASE_VERTEX;
        if (!gles && (major > 4 || (major == 4 && minor >= 2)) &&
            gl_.DrawArraysInstancedBaseInstance != nullptr &&
            gl_.DrawElementsInstancedBaseVertexBaseInstance != nullptr)
            caps.features |= TDRAW_FEATURE_BASE_INSTANCE;
        GLint attribs = 0, ubos = 0;
        gl_.GetIntegerv(GL_MAX_VERTEX_ATTRIBS_, &attribs);
        gl_.GetIntegerv(GL_MAX_UNIFORM_BUFFER_BINDINGS_, &ubos);
        caps.maxVertexAttributes =
            static_cast<uint32_t>(std::clamp(attribs, 0, static_cast<GLint>(kMaxSlots)));
        caps.maxUniformBindings = static_cast<uint32_t>(std::max(ubos, 0));
        gl_.GenVertexArrays(1, &vao_); // core profiles have no default vertex array object
        enabled_ = 0;
        return vao_ != 0 ? TDRAW_OK : TDRAW_ERROR_DEVICE;
    }

    std::string shaderLog(GLuint s) {
        GLint n = 0;
        gl_.GetShaderiv(s, GL_INFO_LOG_LENGTH_, &n);
        std::string log(static_cast<size_t>(std::max(n, 1)), '\0');
        GLsizei got = 0;
        gl_.GetShaderInfoLog(s, static_cast<GLsizei>(log.size()), &got, &log[0]);
        log.resize(static_cast<size_t>(std::max(got, 0)));
        return log;
    }
    std::string programLog(GLuint p) {
        GLint n = 0;
        gl_.GetProgramiv(p, GL_INFO_LOG_LENGTH_, &n);
        std::string log(static_cast<size_t>(std::max(n, 1)), '\0');
        GLsizei got = 0;
        gl_.GetProgramInfoLog(p, static_cast<GLsizei>(log.size()), &got, &log[0]);
        log.resize(static_cast<size_t>(std::max(got, 0)));
        return log;
    }

    void applyVertexState() {
        uint32_t want = 0;
        for (const TdrawVertexAttribute& a : cur_->p.attributes) {
            uint32_t stride = 0, rate = TDRAW_RATE_VERTEX;
            for (const TdrawVertexBinding& b : cur_->p.bindings)
                if (b.slot == a.bufferSlot) {
                    stride = b.stride;
                    rate = b.inputRate;
                }
            const Bound& bound = vb_[a.bufferSlot < kMaxSlots ? a.bufferSlot : 0];
            const FormatInfo f = formatInfo(a.format);
            gl_.BindBuffer(GL_ARRAY_BUFFER_, bound.id);
            gl_.VertexAttribPointer(
                a.location, f.components, f.type, f.normalized, static_cast<GLsizei>(stride),
                reinterpret_cast<const void*>(static_cast<uintptr_t>(bound.offset) + a.offset));
            gl_.VertexAttribDivisor(a.location, rate == TDRAW_RATE_INSTANCE ? 1u : 0u);
            if (a.location < 32) {
                if (!(enabled_ & (1u << a.location)))
                    gl_.EnableVertexAttribArray(a.location);
                want |= 1u << a.location;
            }
        }
        for (uint32_t i = 0; i < 32; ++i)
            if ((enabled_ & (1u << i)) && !(want & (1u << i)))
                gl_.DisableVertexAttribArray(i);
        enabled_ = want;
    }

    Gl gl_;
    GLuint vao_ = 0;
    uint32_t enabled_ = 0;
    std::unordered_map<uint32_t, GlPipeline> pipelines_;
    const GlPipeline* cur_ = nullptr;
    Bound vb_[kMaxSlots];
    Index ib_;
};

} // namespace

std::unique_ptr<Backend> makeGlBackend() {
    return std::make_unique<GlBackend>();
}

} // namespace tessera::draw
