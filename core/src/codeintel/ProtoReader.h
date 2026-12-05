#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ketplus::codeintel {

// Reads protobuf wire format from a byte span the caller keeps alive. It never reads past the
// span: every length is checked, and a malformed field puts the reader in a failed state that
// stops further reads. It knows nothing of the schema; callers read the fields they need and
// skip the rest.
class ProtoReader final {
  public:
    enum class WireType : std::uint8_t { varint = 0, fixed64 = 1, bytes = 2, fixed32 = 5 };

    ProtoReader() = default;
    explicit ProtoReader(std::string_view bytes) noexcept : data_(bytes) {}

    // Moves to the next field. False at the end of the span or after an error.
    [[nodiscard]] bool next();
    [[nodiscard]] std::uint32_t field() const noexcept { return field_; }
    [[nodiscard]] WireType wireType() const noexcept { return wireType_; }
    [[nodiscard]] bool failed() const noexcept { return failed_; }
    // Offset of the current field's value within the span.
    [[nodiscard]] std::size_t valueOffset() const noexcept { return valueOffset_; }

    [[nodiscard]] std::uint64_t varint();
    [[nodiscard]] std::int32_t int32() { return static_cast<std::int32_t>(varint()); }
    [[nodiscard]] std::string_view bytes();
    // A packed `repeated int32`, or one unpacked element. Calls `out` per value.
    template <typename Out> void int32s(Out&& out) {
        if (wireType_ == WireType::varint) {
            out(int32());
            return;
        }
        ProtoReader packed(bytes());
        while (!failed_ && packed.position_ < packed.data_.size()) {
            const auto value = packed.readVarint();
            if (packed.failed_) {
                failed_ = true;
                return;
            }
            out(static_cast<std::int32_t>(value));
        }
    }
    void skip();

  private:
    std::uint64_t readVarint();

    std::string_view data_;
    std::size_t position_{0};
    std::size_t valueOffset_{0};
    std::uint32_t field_{0};
    WireType wireType_{WireType::varint};
    bool consumed_{true};
    bool failed_{false};
};

} // namespace ketplus::codeintel
