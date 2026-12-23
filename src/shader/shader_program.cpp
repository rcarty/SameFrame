#include "shader/shader_program.h"

#include <cstring>
#include <type_traits>
#include <utility>

namespace sameframe {

namespace {

constexpr uint32_t kMagic = 0x35504653;  // "SFP5"

class Writer {
public:
    explicit Writer(std::vector<uint8_t>* bytes) : bytes_(bytes) {}

    template <typename T>
    void value(const T& item) {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto* data = reinterpret_cast<const uint8_t*>(&item);
        bytes_->insert(bytes_->end(), data, data + sizeof(T));
    }
    template <typename T>
    void count(const T& items) {
        value(static_cast<uint32_t>(items.size()));
    }

private:
    std::vector<uint8_t>* bytes_;
};

class Reader {
public:
    explicit Reader(const std::vector<uint8_t>& bytes) : bytes_(bytes) {}

    template <typename T>
    void value(T& item) {
        static_assert(std::is_trivially_copyable_v<T>);
        if (bytes_.size() - used_ < sizeof(T)) {
            ok_ = false;
            return;
        }
        std::memcpy(&item, bytes_.data() + used_, sizeof(T));
        used_ += sizeof(T);
    }
    template <typename T>
    void count(T& items) {
        uint32_t size = 0;
        value(size);
        // everything takes at least a byte, so a damaged count can't ask for lots of memory
        if (size > bytes_.size() - used_) ok_ = false;
        items.resize(ok_ ? size : 0);
    }
    bool finished() const { return ok_ && used_ == bytes_.size(); }

private:
    const std::vector<uint8_t>& bytes_;
    size_t used_ = 0;
    bool ok_ = true;
};

template <typename Archive, typename Items>
void visitAll(Archive& archive, Items& items) {
    archive.count(items);
    for (auto& item : items) archive.value(item);
}

// one list of fields for both directions, so they can't drift apart
template <typename Archive, typename Program>
void visit(Archive& archive, Program& program) {
    archive.count(program.entryPoints);
    for (auto& entry : program.entryPoints) {
        visitAll(archive, entry.name);
        archive.value(entry.stage);
        archive.value(entry.workgroupSize);
        archive.value(entry.threads);
        visitAll(archive, entry.code);
    }
    archive.count(program.groups);
    for (auto& group : program.groups) {
        visitAll(archive, group.name);
        archive.value(group.nativeSpace);
        visitAll(archive, group.entries);
        archive.count(group.bindings);
        for (auto& binding : group.bindings) {
            visitAll(archive, binding.name);
            archive.value(binding.bytes);
            visitAll(archive, binding.file);
            archive.value(binding.count);
            archive.value(binding.perPixel);
            archive.value(binding.nearest);
            archive.value(binding.clamp);
        }
    }
    archive.value(program.pushConstantBytes);
    archive.value(program.pushConstantNativeSlot);
    archive.value(program.bindless);
    archive.value(program.paramsBytes);
    archive.count(program.params);
    for (auto& param : program.params) {
        visitAll(archive, param.name);
        visitAll(archive, param.group);
        archive.value(param.type);
        archive.value(param.components);
        archive.value(param.offset);
        archive.value(param.isColor);
        archive.value(param.hasRange);
        archive.value(param.min);
        archive.value(param.max);
        archive.value(param.value);
    }
}

}

const ShaderEntryPoint* ShaderProgram::find(ShaderStage stage) const {
    for (const ShaderEntryPoint& entry : entryPoints) {
        if (entry.stage == stage) return &entry;
    }
    return nullptr;
}

const ShaderEntryPoint* ShaderProgram::find(const char* name) const {
    for (const ShaderEntryPoint& entry : entryPoints) {
        if (entry.name == name) return &entry;
    }
    return nullptr;
}

std::vector<uint8_t> packProgram(const ShaderProgram& program) {
    std::vector<uint8_t> bytes;
    Writer writer(&bytes);
    writer.value(kMagic);
    visit(writer, program);
    return bytes;
}

bool unpackProgram(const std::vector<uint8_t>& bytes, ShaderProgram* out) {
    Reader reader(bytes);
    uint32_t magic = 0;
    reader.value(magic);
    if (magic != kMagic) return false;
    ShaderProgram program;
    visit(reader, program);
    if (!reader.finished()) return false;
    *out = std::move(program);
    return true;
}

}
