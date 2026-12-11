#include <windows.h>

#include <array>
#include <barrier>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "capture-backend/shared_ring.hpp"
#include "capture-backend/shared_ring_layout.hpp"

namespace {

void require(bool condition, const char* message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

void test_shared_ring() {
  const std::wstring mapping_name =
      L"Local\\SoundFork.CaptureTest." + std::to_wstring(GetCurrentProcessId());
  soundfork::capture::SharedRingPublisher publisher;
  require(
      publisher.open(48000, 64, mapping_name.c_str()),
      "publisher open failed");

  soundfork::capture::SharedRingPublisher second_publisher;
  require(
      !second_publisher.open(48000, 64, mapping_name.c_str()),
      "second producer was not rejected");
  require(publisher.is_open(), "second producer disrupted the first producer");

  soundfork::capture::SharedRingObserver observer;
  require(observer.open(mapping_name.c_str()), "observer open failed");
  soundfork::capture::StreamStatus initial_status;
  require(observer.snapshot(&initial_status), "observer snapshot failed");
  require(initial_status.producer_active, "observer missed producer");
  require(!initial_status.consumer_active, "observer claimed consumer slot");
  require(
      initial_status.format.sample_rate == 48000 &&
          initial_status.format.frames_per_block == 64,
      "observer format mismatch");

  soundfork::capture::SharedRingReader reader;
  require(reader.open(mapping_name.c_str()), "reader open failed");
  soundfork::capture::SharedRingReader second_reader;
  require(
      !second_reader.open(mapping_name.c_str()),
      "second consumer was not rejected");
  require(reader.is_open(), "second consumer disrupted the first consumer");
  soundfork::capture::StreamStatus reader_status;
  require(observer.snapshot(&reader_status), "reader snapshot failed");
  require(reader_status.consumer_active, "observer missed consumer");
  const auto format = reader.format();
  require(
      format.sample_rate == 48000 && format.channel_count == 2 &&
          format.frames_per_block == 64 && format.bytes_per_sample == 4,
      "unexpected stream format");

  std::array<std::int32_t, 64> left{};
  std::array<std::int32_t, 64> right{};
  for (std::size_t frame = 0; frame < left.size(); ++frame) {
    left[frame] = static_cast<std::int32_t>(frame);
    right[frame] = static_cast<std::int32_t>(1000 + frame);
  }
  require(
      publisher.publish_int32_stereo(left.data(), right.data()),
      "initial publish failed");

  std::array<std::int32_t, 128> output{};
  std::uint32_t frames_read = 0;
  require(
      reader.read_int32_stereo(output.data(), output.size(), &frames_read),
      "initial read failed");
  require(frames_read == 64, "read frame count mismatch");
  for (std::size_t frame = 0; frame < left.size(); ++frame) {
    require(output[frame * 2] == left[frame], "left sample mismatch");
    require(output[frame * 2 + 1] == right[frame], "right sample mismatch");
  }

  HANDLE mapping = OpenFileMappingW(
      FILE_MAP_ALL_ACCESS, FALSE, mapping_name.c_str());
  if (mapping == nullptr) {
    throw std::runtime_error("test could not reopen shared mapping");
  }
  void* view = MapViewOfFile(
      mapping,
      FILE_MAP_ALL_ACCESS,
      0,
      0,
      soundfork::capture::detail::kMappingBytes);
  if (view == nullptr) {
    CloseHandle(mapping);
    throw std::runtime_error("test could not map shared layout");
  }
  auto* shared = static_cast<soundfork::capture::detail::SharedHeader*>(view);
  // Simulate the previous active-flag/PID publication gap. An owned role
  // stays exclusive even if another process would observe a zero PID.
  shared->producer_pid = 0;
  shared->consumer_pid = 0;
  const bool duplicate_producer = second_publisher.open(48000, 64, mapping_name.c_str());
  const bool duplicate_consumer = second_reader.open(mapping_name.c_str());
  shared->producer_pid = GetCurrentProcessId();
  shared->consumer_pid = GetCurrentProcessId();
  require(!duplicate_producer && !duplicate_consumer, "missing PID allowed duplicate ownership");
  const std::uint32_t original_frames = shared->frames_per_block;
  shared->frames_per_block = soundfork::capture::kMaxFramesPerBlock;
  require(
      !publisher.publish_int32_stereo(left.data(), right.data()),
      "publisher trusted a modified shared format");
  std::uint32_t rejected_frames = 123;
  require(
      !reader.read_int32_stereo(
          output.data(), output.size(), &rejected_frames) &&
          rejected_frames == 0,
      "reader trusted a modified shared format");
  shared->frames_per_block = original_frames;
  UnmapViewOfFile(view);
  CloseHandle(mapping);

  for (std::uint32_t block = 0;
       block < soundfork::capture::kCapacityBlocks;
       ++block) {
    require(
        publisher.publish_int32_stereo(left.data(), right.data()),
        "ring became full too early");
  }
  require(
      !publisher.publish_int32_stereo(left.data(), right.data()),
      "full ring did not drop the block");
  require(publisher.stats().dropped_blocks == 1, "drop counter mismatch");
  require(
      reader.queued_blocks() == soundfork::capture::kCapacityBlocks,
      "queued block count mismatch");
  require(reader.discard_oldest(4) == 60, "stale block discard mismatch");
  require(reader.queued_blocks() == 4, "discard did not retain four blocks");
  require(
      publisher.publish_int32_stereo(left.data(), right.data()),
      "publisher did not recover after relay discard");

  publisher.close();
  require(!publisher.is_open(), "publisher close failed");
}

void test_raw_layout_and_validation() {
  using namespace soundfork::capture;
  const auto name = L"Local\\SoundFork.RawRingTest." + std::to_wstring(GetCurrentProcessId());
  SharedRingPublisher publisher;
  SharedRingReader reader;
  for (auto format : {SampleFormat::s16le, SampleFormat::s24le, SampleFormat::s32le, SampleFormat::f32le,
      SampleFormat::f64le,SampleFormat::f64be,SampleFormat::s32be24}) {
    require(publisher.open(48000, 64, name.c_str(), format), "raw publisher");
    require(reader.open(name.c_str(), false), "raw reader");
    const auto description = reader.format();
    require(description.sample_format == format && description.layout == ChannelLayout::planar &&
            description.payload_bytes == 128 * sample_bytes(format), "wire format mismatch");
    std::array<std::byte, 512> left{}, right{};
    std::array<std::byte, 1024> raw{};
    const auto plane = description.payload_bytes / 2;
    for (std::size_t i = 0; i < plane; ++i) { left[i] = static_cast<std::byte>(i & 255); right[i] = static_cast<std::byte>((i + 1) & 255); }
    require(publisher.publish_planar(left.data(), right.data()), "raw publish");
    std::uint32_t frames = 99;
    require(!reader.read_planar(raw.data(), description.payload_bytes - 1, &frames) && frames == 0, "short raw destination");
    require(reader.read_planar(raw.data(), raw.size(), &frames) && frames == 64, "raw read");
    require(std::memcmp(raw.data(), left.data(), plane) == 0 &&
            std::memcmp(raw.data() + plane, right.data(), plane) == 0, "planar byte identity");
    struct Mapping {
      HANDLE handle = nullptr; void* view = nullptr;
      ~Mapping() { if (view) UnmapViewOfFile(view); if (handle) CloseHandle(handle); }
    } mapping;
    mapping.handle = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
    require(mapping.handle != nullptr, "raw map handle");
    mapping.view = MapViewOfFile(mapping.handle, FILE_MAP_ALL_ACCESS, 0, 0, detail::kMappingBytes);
    require(mapping.view != nullptr, "raw map view");
    auto* header = static_cast<detail::SharedHeader*>(mapping.view);
    const auto corrupt = [&](std::uint32_t* field, std::uint32_t invalid) {
      const auto saved = *field; *field = invalid;
      require(!publisher.publish_planar(left.data(), right.data()), "modified header accepted by publisher");
      SharedRingReader other;
      require(!other.open(name.c_str()), "modified header accepted by new reader");
      require(!reader.read_planar(raw.data(), raw.size(), &frames), "modified header accepted by reader");
      *field = saved;
    };
    corrupt(&header->version, 2);
    corrupt(&header->sample_format, 999);
    corrupt(&header->channel_layout, 2);
    corrupt(&header->bytes_per_sample, UINT32_MAX);
    corrupt(&header->frames_per_block, UINT32_MAX);
    corrupt(&header->payload_bytes, UINT32_MAX);
    const auto write = header->write_sequence;
    InterlockedExchange64(&header->write_sequence, (std::numeric_limits<LONG64>::max)());
    require(!publisher.publish_planar(left.data(), right.data()) &&
            !reader.read_planar(raw.data(), raw.size(), &frames) && reader.discard_oldest(0) == 0,
            "corrupt sequences accepted");
    InterlockedExchange64(&header->write_sequence, write);
    reader.close();
    publisher.close();
    require(publisher.open(48000, 64, name.c_str(), format) &&
        reader.open(name.c_str(), false) &&
        publisher.publish_planar(left.data(), right.data()), "paused first read fixture");
    const LONG64 stale_cursor = header->read_sequence;
    publisher.close();
    require(publisher.open(48000, 64, name.c_str(), format), "raw generation restart");
    require(publisher.publish_planar(left.data(), right.data()), "new generation publish");
    // Model a consumer paused immediately before committing an old read.
    require(InterlockedCompareExchange64(&header->read_sequence, stale_cursor + 1,
                stale_cursor) != stale_cursor, "new generation reused a stale read cursor");
    require(reader.queued_blocks() == 0 && reader.discard_oldest(0) == 0 &&
            publisher.stats().consumed_blocks == 0, "old reader modified a new generation queue");
    require(!reader.stream_active() && !reader.read_planar(raw.data(), raw.size(), &frames), "stale generation readable");
    require(reader.open(name.c_str(), false) &&
        reader.read_planar(raw.data(), raw.size(), &frames) && frames == 64,
        "replacement reader lost the first block");
    require(publisher.stats().published_blocks == 1 && publisher.stats().consumed_blocks == 1,
        "absolute cursors leaked into per-stream statistics");
    reader.close(); publisher.close();
  }
  require(!publisher.open(48000, UINT32_MAX, name.c_str()) &&
          !publisher.open(48000, 64, name.c_str(), SampleFormat::invalid), "invalid publisher format accepted");
  require(!publisher.open(48000,4097,name.c_str(),SampleFormat::f64le),"oversized Float64 slot accepted");
  require(publisher.open(48000,4096,name.c_str(),SampleFormat::f64be),"maximum Float64 block rejected");
  require(reader.open(name.c_str()),"maximum Float64 reader");
  std::vector<std::byte> max_plane(4096*8,std::byte{0x5a}), max_raw(4096*16);
  for(unsigned slot=0;slot<kCapacityBlocks+1;++slot) {
    require(publisher.publish_planar(max_plane.data(),max_plane.data()),"maximum slot publish");
    std::uint32_t count=0;
    require(reader.read_planar(max_raw.data(),max_raw.size(),&count) && count==4096,"maximum slot read");
    require(std::memcmp(max_raw.data(),max_plane.data(),max_plane.size())==0 &&
        std::memcmp(max_raw.data()+max_plane.size(),max_plane.data(),max_plane.size())==0,"maximum slot byte identity");
  }
  reader.close();
  publisher.close();
  for (auto rate : kCaptureSampleRates) {
    require(publisher.open(rate,64,name.c_str()), "supported source rate rejected");
    require(reader.open(name.c_str()) && reader.format().sample_rate==rate, "source rate lost");
    reader.close(); publisher.close();
  }
  for (auto rate : {0U, 1U, 44099U, 48001U, UINT32_MAX}) {
    require(!publisher.open(rate,64,name.c_str()), "invalid source rate accepted");
  }
  require(publisher.open_disabled(CaptureError::sample_format, name.c_str()), "disabled diagnostic mapping");
  SharedRingObserver observer; StreamStatus status;
  require(observer.open(name.c_str()) && observer.snapshot(&status) && !status.producer_active &&
          status.capture_error == CaptureError::sample_format && !reader.open(name.c_str()), "disabled mapping consumable");
}

void test_simultaneous_claims() {
  using namespace soundfork::capture;
  const auto name = L"Local\\SoundFork.ConcurrentRing." + std::to_wstring(GetCurrentProcessId());
  SharedRingPublisher publishers[2];
  SharedRingReader readers[2];
  const auto race = [](auto open) {
    bool acquired[2]{};
    std::barrier start(2);
    std::jthread peer([&] {
      start.arrive_and_wait();
      acquired[0] = open(0);
    });
    start.arrive_and_wait();
    acquired[1] = open(1);
    peer.join();
    return acquired[0] != acquired[1];
  };
  require(race([&](int index) { return publishers[index].open(48000, 64, name.c_str()); }),
      "simultaneous producer opens did not leave exactly one owner");
  require(race([&](int index) { return readers[index].open(name.c_str()); }),
      "simultaneous consumer opens did not leave exactly one owner");
}

void test_process_exit_releases_claims(const wchar_t* executable) {
  using namespace soundfork::capture;
  const auto name = L"Local\\SoundFork.RingOwnerExit." + std::to_wstring(GetCurrentProcessId());
  SharedRingPublisher publisher;
  SharedRingObserver observer;
  require(publisher.open(48000, 64, name.c_str()) && observer.open(name.c_str()), "exit fixture mapping");
  // Keep the mapping alive across child exits so the published owner metadata stays behind.
  publisher.close();
  const auto exit_with_claim = [&](const wchar_t* role) {
    std::wstring command = L"\"" + std::wstring(executable) + L"\" " + role + L" " + name;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    require(CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process) != FALSE, "owner fixture could not start");
    soundfork::platform::UniqueHandle child{process.hProcess}, thread{process.hThread};
    if (WaitForSingleObject(child.value, 5000) != WAIT_OBJECT_0) {
      TerminateProcess(child.value, 1);
      throw std::runtime_error("owner fixture did not exit");
    }
    DWORD code = 1;
    require(GetExitCodeProcess(child.value, &code) && code == 0, "child failed to acquire ring");
  };
  exit_with_claim(L"--exit-producer");
  require(publisher.open(48000, 64, name.c_str()), "producer could not recover after process exit");
  exit_with_claim(L"--exit-consumer");
  SharedRingReader reader;
  require(reader.open(name.c_str()), "consumer could not recover after process exit");
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc == 3 && std::wstring_view(argv[1]) == L"--exit-producer") {
    soundfork::capture::SharedRingPublisher publisher;
    ExitProcess(publisher.open(48000, 64, argv[2]) ? 0 : 1);
  }
  if (argc == 3 && std::wstring_view(argv[1]) == L"--exit-consumer") {
    soundfork::capture::SharedRingReader reader;
    ExitProcess(reader.open(argv[2]) ? 0 : 1);
  }
  try {
    test_shared_ring();
    test_raw_layout_and_validation();
    test_simultaneous_claims();
    test_process_exit_releases_claims(argv[0]);
    std::cout << "SoundFork shared capture ring tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "SoundFork shared capture ring test failure: " << error.what()
              << '\n';
    return 1;
  }
}
