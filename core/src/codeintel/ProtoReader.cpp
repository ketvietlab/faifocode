#include "codeintel/ProtoReader.h"

namespace ketplus::codeintel {

std::uint64_t ProtoReader::readVarint() {
    std::uint64_t value = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (position_ >= data_.size()) {
            failed_ = true;
            return 0;
        }
        const auto byte = static_cast<std::uint8_t>(data_[position_++]);
        value |= std::uint64_t(byte & 0x7f) << shift;
        if ((byte & 0x80) == 0)
            return value;
    }
    failed_ = true;
    return 0;
}

bool ProtoReader::next() {
    if (failed_)
        return false;
    if (!consumed_)
        skip();
    if (failed_ || position_ >= data_.size())
        return false;
    const auto key = readVarint();
    if (failed_)
        return false;
    const auto type = static_cast<std::uint8_t>(key & 7);
    if (type != 0 && type != 1 && type != 2 && type != 5) {
        failed_ = true; // groups (3, 4) and unknown types are not part of proto3
        return false;
    }
    field_ = static_cast<std::uint32_t>(key >> 3);
    if (field_ == 0) {
        failed_ = true;
        return false;
    }
    wireType_ = static_cast<WireType>(type);
    valueOffset_ = position_;
    consumed_ = false;
    return true;
}

std::uint64_t ProtoReader::varint() {
    consumed_ = true;
    if (wireType_ != WireType::varint) {
        failed_ = true;
        return 0;
    }
    return readVarint();
}

std::string_view ProtoReader::bytes() {
    consumed_ = true;
    if (wireType_ != WireType::bytes) {
        failed_ = true;
        return {};
    }
    const auto length = readVarint();
    if (failed_ || length > data_.size() - position_) {
        failed_ = true;
        return {};
    }
    const auto value = data_.substr(position_, static_cast<std::size_t>(length));
    position_ += static_cast<std::size_t>(length);
    return value;
}

void ProtoReader::skip() {
    consumed_ = true;
    switch (wireType_) {
    case WireType::varint:
        (void)readVarint();
        return;
    case WireType::bytes:
        consumed_ = false;
        (void)bytes();
        return;
    case WireType::fixed64:
    case WireType::fixed32: {
        const std::size_t size = wireType_ == WireType::fixed64 ? 8 : 4;
        if (size > data_.size() - position_) {
            failed_ = true;
            return;
        }
        position_ += size;
        return;
    }
    }
}

} // namespace ketplus::codeintel
