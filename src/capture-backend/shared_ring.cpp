#include "capture-backend/shared_ring.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <emmintrin.h>
#include <string>

#include "capture-backend/shared_ring_layout.hpp"

namespace soundfork::capture {
namespace {

using detail::SharedHeader;
using detail::kDataBytes;
using detail::kHeaderBytes;
using detail::kMagic;
using detail::kMappingBytes;
using detail::kVersion;

SharedHeader* header(void* view) noexcept {
  return static_cast<SharedHeader*>(view);
}

const SharedHeader* header(const void* view) noexcept {
  return static_cast<const SharedHeader*>(view);
}

std::int32_t* data(void* view) noexcept {
  return reinterpret_cast<std::int32_t*>(
      static_cast<std::byte*>(view) + kHeaderBytes);
}

LONG64 load64(const volatile LONG64* value) noexcept {
  return InterlockedCompareExchange64(
      const_cast<volatile LONG64*>(value), 0, 0);
}

LONG load32(const volatile LONG* value) noexcept {
  return InterlockedCompareExchange(const_cast<volatile LONG*>(value), 0, 0);
}

LONG64 observe64(const volatile LONG64* value) noexcept {
  // MOVQ reads one aligned 64-bit value even in x86, without attempting a write
  // to the observer's read-only mapping. Writers still use Interlocked APIs.
  LONG64 snapshot = 0;
  std::atomic_signal_fence(std::memory_order_seq_cst);
  const auto packed = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(
      const_cast<const LONG64*>(value)));
  _mm_storel_epi64(reinterpret_cast<__m128i*>(&snapshot), packed);
  std::atomic_signal_fence(std::memory_order_seq_cst);
  return snapshot;
}

StreamStats snapshot_stats(const SharedHeader* shared) noexcept {
  const LONG64 generation = observe64(&shared->generation);
  const LONG64 base = observe64(&shared->sequence_base);
  const LONG64 read = observe64(&shared->read_sequence);
  const LONG64 write = observe64(&shared->write_sequence);
  const LONG64 dropped = observe64(&shared->dropped_blocks);
  if ((generation & 1) != 0 || generation != observe64(&shared->generation) ||
      base < 0 || read < base || write < read || dropped < 0) return {};
  return {static_cast<std::uint64_t>(write - base),
          static_cast<std::uint64_t>(read - base),
          static_cast<std::uint64_t>(dropped)};
}

bool mapping_region_is_valid(const void* view) noexcept {
  MEMORY_BASIC_INFORMATION information{};
  return view != nullptr &&
         VirtualQuery(view, &information, sizeof(information)) ==
             sizeof(information) &&
         information.AllocationBase == view &&
         information.State == MEM_COMMIT &&
         information.RegionSize >= kMappingBytes;
}

bool process_is_alive(std::uint32_t process_id) noexcept {
  if (process_id == 0) {
    return false;
  }
  HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, process_id);
  if (process == nullptr) {
    return GetLastError() != ERROR_INVALID_PARAMETER;
  }
  const DWORD wait_result = WaitForSingleObject(process, 0);
  CloseHandle(process);
  return wait_result == WAIT_TIMEOUT;
}

platform::UniqueHandle claim_ring_role(const wchar_t* mapping_name, const wchar_t* suffix) noexcept {
  try {
    const std::wstring name = std::wstring(mapping_name) + suffix;
    // The event is a lifetime marker. It is never signalled or waited on.
    // Its creation atomically claims the role, and Windows closes it on process exit.
    platform::UniqueHandle marker{CreateEventW(nullptr, TRUE, FALSE, name.c_str())};
    if (!marker || GetLastError() == ERROR_ALREADY_EXISTS) return platform::UniqueHandle{};
    return marker;
  } catch (...) {
    return platform::UniqueHandle{};
  }
}

bool valid_header(const SharedHeader* value) noexcept {
  return value != nullptr && value->magic == kMagic &&
         value->version == kVersion &&
         value->header_bytes == kHeaderBytes &&
         value->mapping_bytes == kMappingBytes &&
         supported_sample_rate(value->sample_rate) &&
         value->channel_count == kChannelCount &&
         sample_bytes(static_cast<SampleFormat>(value->sample_format)) != 0 &&
         value->bytes_per_sample == sample_bytes(static_cast<SampleFormat>(value->sample_format)) &&
         value->channel_layout == static_cast<std::uint32_t>(ChannelLayout::planar) &&
         value->capacity_blocks == kCapacityBlocks &&
         value->max_frames_per_block == kMaxFramesPerBlock &&
         value->frames_per_block > 0 &&
         value->frames_per_block <= kMaxFramesPerBlock &&
         value->payload_bytes == value->frames_per_block * 2 * value->bytes_per_sample &&
         value->payload_bytes <= kMaxPayloadBytes &&
         value->format_checksum == detail::format_checksum(
                                       value->sample_rate,
                                       value->frames_per_block,
                                       static_cast<SampleFormat>(value->sample_format));
}

bool header_matches_format(
    const SharedHeader* value, const StreamFormat& format) noexcept {
  return valid_header(value) && value->sample_rate == format.sample_rate &&
         value->channel_count == format.channel_count &&
         value->frames_per_block == format.frames_per_block &&
         value->bytes_per_sample == format.bytes_per_sample &&
         value->sample_format == static_cast<std::uint32_t>(format.sample_format) &&
         value->channel_layout == static_cast<std::uint32_t>(format.layout) &&
         value->payload_bytes == format.payload_bytes;
}

}  // namespace

SharedRingPublisher::~SharedRingPublisher() {
  close();
}

bool SharedRingPublisher::open(
    std::uint32_t sample_rate,
    std::uint32_t frames_per_block,
    const wchar_t* mapping_name, SampleFormat sample_format, CaptureError status) noexcept {
  close();
  if (!supported_sample_rate(sample_rate) || sample_bytes(sample_format) == 0 || frames_per_block == 0 ||
      frames_per_block > kMaxPayloadBytes / (2 * sample_bytes(sample_format)) ||
      frames_per_block > kMaxFramesPerBlock || mapping_name == nullptr ||
      mapping_name[0] == L'\0') {
    return false;
  }

  ownership_ = claim_ring_role(mapping_name, L".ProducerOwner");
  if (!ownership_) return false;
  mapping_ = CreateFileMappingW(
      INVALID_HANDLE_VALUE,
      nullptr,
      PAGE_READWRITE,
      0,
      static_cast<DWORD>(kMappingBytes),
      mapping_name);
  if (mapping_ == nullptr) {
    close();
    return false;
  }
  const bool newly_created = GetLastError() != ERROR_ALREADY_EXISTS;
  view_ = MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, kMappingBytes);
  if (!mapping_region_is_valid(view_)) {
    close();
    return false;
  }

  SharedHeader* shared = header(view_);
  if (shared->magic != kMagic || shared->version != kVersion ||
      shared->header_bytes != kHeaderBytes ||
      shared->mapping_bytes != kMappingBytes) {
    if (!newly_created) { close(); return false; }
    std::memset(shared, 0, kHeaderBytes);
    shared->magic = kMagic;
    shared->version = kVersion;
    shared->header_bytes = static_cast<std::uint32_t>(kHeaderBytes);
    shared->mapping_bytes = static_cast<std::uint32_t>(kMappingBytes);
  }

  if (load32(&shared->producer_active) != 0 && process_is_alive(shared->producer_pid)) {
    close();
    return false;
  }
  owns_producer_ = true;
  InterlockedExchange(&shared->ready, 0);
  shared->producer_pid = GetCurrentProcessId();
  InterlockedExchange(&shared->producer_active, 1);
  const LONG64 previous_generation = load64(&shared->generation);
  if (previous_generation < 0 || previous_generation > (std::numeric_limits<LONG64>::max)() - 4) {
    close(); return false;
  }
  const LONG64 configuring_generation =
      (previous_generation & 1) != 0 ? previous_generation
                                     : previous_generation + 1;
  InterlockedExchange64(&shared->generation, configuring_generation);
  const LONG64 last_cursor = (std::max)(load64(&shared->read_sequence),
                                       load64(&shared->write_sequence));
  if (last_cursor < 0 || last_cursor >= (std::numeric_limits<LONG64>::max)() - 1) {
    close();
    return false;
  }
  // Never reuse a cursor while this mapping survives. A suspended reader's
  // compare-exchange must fail once the producer sets the new read cursor.
  const LONG64 base = previous_generation == 0 ? 0 : last_cursor + 1;
  InterlockedExchange64(&shared->read_sequence, base);
  InterlockedExchange64(&shared->write_sequence, base);
  InterlockedExchange64(&shared->sequence_base, base);
  format_ = {
      sample_rate,
      kChannelCount,
      frames_per_block,
      sample_bytes(sample_format), sample_format, ChannelLayout::planar,
      frames_per_block * 2 * sample_bytes(sample_format)};
  shared->sample_rate = sample_rate;
  shared->channel_count = kChannelCount;
  shared->frames_per_block = frames_per_block;
  shared->bytes_per_sample = format_.bytes_per_sample;
  shared->sample_format = static_cast<std::uint32_t>(sample_format);
  shared->channel_layout = static_cast<std::uint32_t>(ChannelLayout::planar);
  shared->payload_bytes = format_.payload_bytes;
  InterlockedExchange(&shared->capture_error, static_cast<LONG>(status));
  shared->capacity_blocks = kCapacityBlocks;
  shared->max_frames_per_block = kMaxFramesPerBlock;
  shared->format_checksum = detail::format_checksum(sample_rate, frames_per_block, sample_format);
  InterlockedExchange64(&shared->dropped_blocks, 0);
  // File-backed pages are committed lazily. Touch every capture page before
  // streaming so the ASIO callback does not take first-touch page faults.
  std::memset(data(view_), 0, kDataBytes);
  generation_ = configuring_generation + 1;
  InterlockedExchange64(&shared->generation, generation_);
  InterlockedExchange(&shared->ready, status == CaptureError::none ? 1 : 0);
  return true;
}

bool SharedRingPublisher::open_disabled(CaptureError reason, const wchar_t* mapping_name) noexcept {
  // Valid placeholder geometry for diagnostics only; ready stays false and no
  // reader may consume it. It does not claim to be the backend's real format.
  return open(48000, 64, mapping_name, SampleFormat::s32le, reason);
}

void SharedRingPublisher::disable(CaptureError reason) noexcept {
  if (!is_open()) return;
  InterlockedExchange(&header(view_)->capture_error, static_cast<LONG>(reason));
  InterlockedExchange(&header(view_)->ready, 0);
}

void SharedRingPublisher::close() noexcept {
  if (view_ != nullptr && owns_producer_) {
    SharedHeader* shared = header(view_);
    InterlockedExchange(&shared->ready, 0);
    shared->producer_pid = 0;
    InterlockedExchange(&shared->producer_active, 0);
  }
  owns_producer_ = false;
  format_ = {};
  generation_ = 0;
  if (view_ != nullptr) {
    UnmapViewOfFile(view_);
    view_ = nullptr;
  }
  if (mapping_ != nullptr) {
    CloseHandle(mapping_);
    mapping_ = nullptr;
  }
  ownership_.reset();
}

bool SharedRingPublisher::publish_int32_stereo(
    const std::int32_t* left,
    const std::int32_t* right) noexcept {
  return format_.sample_format == SampleFormat::s32le && publish_planar(left, right);
}

bool SharedRingPublisher::publish_planar(const void* left, const void* right) noexcept {
  if (view_ == nullptr || left == nullptr || right == nullptr ||
      format_.frames_per_block == 0) {
    return false;
  }
  SharedHeader* shared = header(view_);
  if (load32(&shared->ready) == 0 || load64(&shared->generation) != generation_ ||
      !header_matches_format(shared, format_)) {
    return false;
  }

  const LONG64 write = load64(&shared->write_sequence);
  const LONG64 read = load64(&shared->read_sequence);
  if (write < 0 || read < 0 || read > write || write == (std::numeric_limits<LONG64>::max)()) return false;
  if (write - read >= static_cast<LONG64>(kCapacityBlocks)) {
    InterlockedIncrement64(&shared->dropped_blocks);
    return false;
  }

  const std::size_t slot = static_cast<std::size_t>(write) % kCapacityBlocks;
  auto* destination = static_cast<std::byte*>(view_) + detail::block_offset(slot);
  const std::size_t plane_bytes = format_.payload_bytes / 2;
  std::memcpy(destination, left, plane_bytes);
  std::memcpy(destination + plane_bytes, right, plane_bytes);
  InterlockedExchange64(&shared->write_sequence, write + 1);
  return true;
}

bool SharedRingPublisher::is_open() const noexcept {
  return view_ != nullptr && owns_producer_;
}

StreamStats SharedRingPublisher::stats() const noexcept {
  if (view_ == nullptr) {
    return {};
  }
  return snapshot_stats(header(view_));
}

SharedRingReader::~SharedRingReader() {
  close();
}

bool SharedRingPublisher::consumer_active() const noexcept {
  if (!is_open()) return false;
  const auto* shared = header(view_);
  return load32(&shared->consumer_active) != 0;
}

bool SharedRingReader::open(
    const wchar_t* mapping_name, bool start_at_latest) noexcept {
  close();
  if (mapping_name == nullptr || mapping_name[0] == L'\0') {
    return false;
  }
  ownership_ = claim_ring_role(mapping_name, L".ConsumerOwner");
  if (!ownership_) return false;
  mapping_ = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, mapping_name);
  if (mapping_ == nullptr) {
    close();
    return false;
  }
  view_ = MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, kMappingBytes);
  if (!mapping_region_is_valid(view_)) {
    close();
    return false;
  }

  SharedHeader* shared = header(view_);
  const LONG64 generation = load64(&shared->generation);
  if ((generation & 1) != 0 || !valid_header(shared) ||
      load32(&shared->ready) == 0 || load32(&shared->producer_active) == 0) {
    close();
    return false;
  }
  if (load32(&shared->consumer_active) != 0 && process_is_alive(shared->consumer_pid)) {
    close();
    return false;
  }
  format_ = {
      shared->sample_rate,
      shared->channel_count,
      shared->frames_per_block,
      shared->bytes_per_sample, static_cast<SampleFormat>(shared->sample_format),
      static_cast<ChannelLayout>(shared->channel_layout), shared->payload_bytes};
  if (load64(&shared->generation) != generation ||
      !header_matches_format(shared, format_)) {
    close();
    return false;
  }
  shared->consumer_pid = GetCurrentProcessId();
  InterlockedExchange(&shared->consumer_active, 1);
  owns_consumer_ = true;
  generation_ = generation;
  if (start_at_latest) {
    const LONG64 read = load64(&shared->read_sequence);
    const LONG64 write = load64(&shared->write_sequence);
    if (read < 0 || write < read || write - read > kCapacityBlocks ||
        load64(&shared->generation) != generation ||
        load32(&shared->ready) == 0 ||
        InterlockedCompareExchange64(&shared->read_sequence, write, read) != read) {
      close();
      return false;
    }
  }
  return true;
}

void SharedRingReader::close() noexcept {
  if (view_ != nullptr && owns_consumer_) {
    SharedHeader* shared = header(view_);
    shared->consumer_pid = 0;
    InterlockedExchange(&shared->consumer_active, 0);
  }
  owns_consumer_ = false;
  format_ = {};
  generation_ = 0;
  if (view_ != nullptr) {
    UnmapViewOfFile(view_);
    view_ = nullptr;
  }
  if (mapping_ != nullptr) {
    CloseHandle(mapping_);
    mapping_ = nullptr;
  }
  ownership_.reset();
}

bool SharedRingReader::read_int32_stereo(
    std::int32_t* interleaved,
    std::size_t sample_capacity,
    std::uint32_t* frames_read) noexcept {
  return read_block(interleaved, sample_capacity, frames_read, ReadMode::integer);
}

bool SharedRingReader::read_float_stereo(float* interleaved, std::size_t capacity,
                                       std::uint32_t* frames_read) noexcept {
  return read_block(interleaved, capacity, frames_read, ReadMode::floating);
}

bool SharedRingReader::read_planar(void* payload, std::size_t capacity,
                                 std::uint32_t* frames_read) noexcept {
  return read_block(payload, capacity, frames_read, ReadMode::raw);
}

bool SharedRingReader::read_block(void* interleaved, std::size_t sample_capacity,
                                std::uint32_t* frames_read, ReadMode mode) noexcept {
  if (frames_read != nullptr) {
    *frames_read = 0;
  }
  if (view_ == nullptr || interleaved == nullptr || frames_read == nullptr) {
    return false;
  }

  SharedHeader* shared = header(view_);
  if (load32(&shared->ready) == 0 || !header_matches_format(shared, format_)) {
    return false;
  }
  const std::size_t required_samples =
      static_cast<std::size_t>(format_.frames_per_block) * kChannelCount;
  if (sample_capacity < (mode == ReadMode::raw ? format_.payload_bytes : required_samples)) {
    return false;
  }

  const LONG64 read = load64(&shared->read_sequence);
  const LONG64 write = load64(&shared->write_sequence);
  if (read < 0 || write < 0 || read >= write || write - read > kCapacityBlocks) {
    return false;
  }

  const LONG64 generation = load64(&shared->generation);
  if ((generation & 1) != 0 || generation != generation_) {
    return false;
  }
  const std::size_t slot = static_cast<std::size_t>(read) % kCapacityBlocks;
  const auto* source = static_cast<const std::byte*>(view_) + detail::block_offset(slot);
  if (mode == ReadMode::raw) std::memcpy(interleaved, source, format_.payload_bytes);
  else if (mode == ReadMode::integer) {
    if (!decode_planar(format_.sample_format, format_.frames_per_block, source, format_.payload_bytes,
                       static_cast<std::int32_t*>(interleaved), sample_capacity)) return false;
  } else {
    if (!decode_planar(format_.sample_format, format_.frames_per_block, source, format_.payload_bytes,
                       static_cast<float*>(interleaved), sample_capacity)) return false;
  }
  if (load64(&shared->generation) != generation ||
      load32(&shared->ready) == 0) {
    return false;
  }
  if (InterlockedCompareExchange64(&shared->read_sequence, read + 1, read) != read) return false;
  *frames_read = format_.frames_per_block;
  return true;
}

bool SharedRingReader::is_open() const noexcept {
  return view_ != nullptr && owns_consumer_;
}

StreamFormat SharedRingReader::format() const noexcept {
  return format_;
}

bool SharedRingReader::stream_active() const noexcept {
  if (!is_open()) {
    return false;
  }
  const auto* shared = header(view_);
  return load64(&shared->generation) == generation_ &&
         load32(&shared->ready) != 0 &&
         load32(&shared->producer_active) != 0 &&
         header_matches_format(shared, format_) &&
         process_is_alive(shared->producer_pid);
}

StreamStats SharedRingReader::stats() const noexcept {
  if (view_ == nullptr) {
    return {};
  }
  return snapshot_stats(header(view_));
}

std::uint64_t SharedRingReader::queued_blocks() const noexcept {
  if (view_ == nullptr) {
    return 0;
  }
  const SharedHeader* shared = header(view_);
  if (load32(&shared->ready) == 0 || load64(&shared->generation) != generation_ ||
      !header_matches_format(shared, format_)) {
    return 0;
  }
  const LONG64 read = load64(&shared->read_sequence);
  const LONG64 write = load64(&shared->write_sequence);
  if (read < 0 || write < 0 || write <= read || write - read > kCapacityBlocks) {
    return 0;
  }
  return (std::min)(
      static_cast<std::uint64_t>(write - read),
      static_cast<std::uint64_t>(kCapacityBlocks));
}

std::uint64_t SharedRingReader::discard_oldest(
    std::uint64_t keep_blocks) noexcept {
  if (view_ == nullptr) {
    return 0;
  }
  SharedHeader* shared = header(view_);
  if (load32(&shared->ready) == 0 || load64(&shared->generation) != generation_ ||
      !header_matches_format(shared, format_)) {
    return 0;
  }
  keep_blocks = (std::min)(
      keep_blocks, static_cast<std::uint64_t>(kCapacityBlocks));
  const LONG64 read = load64(&shared->read_sequence);
  const LONG64 write = load64(&shared->write_sequence);
  if (read < 0 || write < 0 || write < read || write - read > kCapacityBlocks ||
      write - read <= static_cast<LONG64>(keep_blocks)) {
    return 0;
  }
  const LONG64 replacement = write - static_cast<LONG64>(keep_blocks);
  if (load64(&shared->generation) != generation_ || load32(&shared->ready) == 0 ||
      InterlockedCompareExchange64(&shared->read_sequence, replacement, read) != read) return 0;
  return static_cast<std::uint64_t>(replacement - read);
}

SharedRingObserver::~SharedRingObserver() {
  close();
}

bool SharedRingObserver::open(const wchar_t* mapping_name) noexcept {
  close();
  if (mapping_name == nullptr || mapping_name[0] == L'\0') {
    return false;
  }
  mapping_ = OpenFileMappingW(FILE_MAP_READ, FALSE, mapping_name);
  if (mapping_ == nullptr) {
    return false;
  }
  view_ = MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, kMappingBytes);
  if (!mapping_region_is_valid(view_)) {
    if (view_ != nullptr) {
      UnmapViewOfFile(view_);
      view_ = nullptr;
    }
    CloseHandle(mapping_);
    mapping_ = nullptr;
    return false;
  }
  if (!valid_header(header(view_))) {
    close();
    return false;
  }
  return true;
}

void SharedRingObserver::close() noexcept {
  if (view_ != nullptr) {
    UnmapViewOfFile(view_);
    view_ = nullptr;
  }
  if (mapping_ != nullptr) {
    CloseHandle(mapping_);
    mapping_ = nullptr;
  }
}

bool SharedRingObserver::snapshot(StreamStatus* status) const noexcept {
  if (status == nullptr) {
    return false;
  }
  *status = {};
  if (view_ == nullptr) {
    return false;
  }
  const SharedHeader* shared = header(view_);
  if (!valid_header(shared)) {
    return false;
  }
  // The observer maps the section read-only. Its values are informational, so
  // aligned volatile loads are sufficient and avoid write-style interlocked
  // operations on a read-only view.
  const bool producer_alive =
      shared->producer_active != 0 && process_is_alive(shared->producer_pid);
  const bool consumer_alive =
      shared->consumer_active != 0 && process_is_alive(shared->consumer_pid);
  status->capture_error = static_cast<CaptureError>(shared->capture_error);
  status->producer_active = shared->ready != 0 && producer_alive;
  status->consumer_active = consumer_alive;
  status->producer_pid = producer_alive ? shared->producer_pid : 0;
  status->consumer_pid = consumer_alive ? shared->consumer_pid : 0;
  status->format = {
      shared->sample_rate,
      shared->channel_count,
      shared->frames_per_block,
      shared->bytes_per_sample, static_cast<SampleFormat>(shared->sample_format),
      static_cast<ChannelLayout>(shared->channel_layout), shared->payload_bytes};
  status->stats = snapshot_stats(shared);
  return true;
}

bool SharedRingObserver::is_open() const noexcept {
  return view_ != nullptr;
}

}  // namespace soundfork::capture
