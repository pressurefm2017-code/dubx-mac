#ifndef QMAP_IPC_H
#define QMAP_IPC_H

#include "decode_ipc.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

constexpr std::size_t QMapDecodeCapacity = qmap_decode_ipc::max_rows;
constexpr std::size_t QMapDecodeRowSize = qmap_decode_ipc::row_size;

static_assert (QMapDecodeRowSize == 80,
               "QMAP IPC must use the fixed 80-byte decoder row");

enum class QMapClickAction : std::int32_t
{
  None = 0,
  Disarm = 1,
  Select = 2,
  SelectAndEnableTx = 3,
};

using QMapDecodeBlock = qmap_decode_ipc::DecodeRows;

struct QMapClickMailbox
{
  char selectedDecode[QMapDecodeRowSize];
  QMapClickAction action;
};

// The main program's "Wide (QMAP)" button: a request to show or hide QMAP's
// windows, and the counters by which each program sees that the other runs.
enum class QMapWideRequest : std::int32_t
{
  None = 0,
  Show = 1,
  Hide = 2,
};

struct QMapControl
{
  QMapWideRequest wideRequest;    // Main program -> QMAP; QMAP resets it to None when taken.
  std::uint32_t mainHeartbeat;    // Advanced once per second by the main program.
  std::uint32_t qmapHeartbeat;    // Advanced once per second by QMAP.
  std::int32_t qmapVisible;       // QMAP: 1 while a wideband window is shown, otherwise 0.
};

struct QMapSharedMemory
{
  QMapDecodeBlock decodes;
  QMapClickMailbox click;
  QMapControl control;
};

static_assert (sizeof (std::int32_t) == 4, "QMAP IPC requires 32-bit integers");
static_assert (std::is_standard_layout<QMapClickMailbox>::value,
               "QMAP click mailbox must have a stable field layout");
static_assert (std::is_trivially_copyable<QMapClickMailbox>::value,
               "QMAP click mailbox must support byte-for-byte copying");
static_assert (offsetof (QMapClickMailbox, action) == QMapDecodeRowSize,
               "QMAP click request offset changed");
static_assert (sizeof (QMapClickMailbox) == QMapDecodeRowSize + sizeof (std::int32_t),
               "QMAP click mailbox size changed");
static_assert (std::is_standard_layout<QMapSharedMemory>::value,
               "QMAP shared memory must have a stable field layout");
static_assert (std::is_trivially_copyable<QMapSharedMemory>::value,
               "QMAP shared memory must support byte-for-byte copying");
static_assert (offsetof (QMapSharedMemory, decodes) == 0,
               "QMAP decode block must start the shared segment");
static_assert (offsetof (QMapSharedMemory, click) == sizeof (QMapDecodeBlock),
               "QMAP click mailbox offset changed");
static_assert (std::is_standard_layout<QMapControl>::value
               && std::is_trivially_copyable<QMapControl>::value
               && sizeof (QMapControl) == 4 * sizeof (std::int32_t),
               "QMAP control block must have a stable field layout");
static_assert (offsetof (QMapSharedMemory, control)
               == sizeof (QMapDecodeBlock) + sizeof (QMapClickMailbox),
               "QMAP control block offset changed");
static_assert (sizeof (QMapSharedMemory)
               == sizeof (QMapDecodeBlock) + sizeof (QMapClickMailbox) + sizeof (QMapControl),
               "QMAP IPC wire layout changed");

// A whole number of 4 KiB pages: that is the size Windows reports for an
// attached segment, and the size is how a foreign layout is recognised.
constexpr std::size_t QMapSharedMemorySize {qmap_decode_ipc::shared_memory_size};

static_assert (QMapSharedMemorySize % 4096 == 0,
               "QMAP shared memory must be a whole number of pages");
static_assert (sizeof (QMapSharedMemory) <= QMapSharedMemorySize,
               "QMAP IPC exceeds the shared-memory segment");

// A segment of any other size was made by a program with another layout
// (stock WSJT-X or QMAP, an older DUBX): it is refused, not partly used.
constexpr bool qmapDecoderRegionAvailable (std::size_t mappedSize) noexcept
{
  return mappedSize == QMapSharedMemorySize;
}

constexpr bool qmapClickMailboxAvailable (std::size_t mappedSize) noexcept
{
  return qmapDecoderRegionAvailable (mappedSize);
}

constexpr std::size_t qmapClearLength (std::size_t mappedSize) noexcept
{
  return std::min (mappedSize, QMapSharedMemorySize);
}

inline void clearQMapSharedMemory (void * mappedData,
                                   std::size_t mappedSize) noexcept
{
  if (mappedData) std::memset (mappedData, 0, qmapClearLength (mappedSize));
}

inline void publishQMapDecodeBlock (QMapSharedMemory& shared,
                                    QMapDecodeBlock& publication) noexcept
{
  publication.nWDecoderBusy = shared.decodes.nWDecoderBusy;
  publication.nWTransmitting = shared.decodes.nWTransmitting;
  publication.kHzRequested = shared.decodes.kHzRequested;
  shared.decodes = publication;
}

inline bool acknowledgeQMapDecodeBatch (QMapDecodeBlock& shared) noexcept
{
  if (shared.nQDecoderDone == 0) return false;
  shared.ndecodes = 0;
  shared.nQDecoderDone = 0;
  return true;
}

// QMAP's once-per-second turn: report its state, take the pending request.
inline QMapWideRequest exchangeQMapControl (QMapControl& control, bool visible) noexcept
{
  auto const request = control.wideRequest;
  control.wideRequest = QMapWideRequest::None;
  ++control.qmapHeartbeat;
  control.qmapVisible = visible ? 1 : 0;
  return request;
}

// Follows the other program's heartbeat counter; poll it once per second.
struct QMapHeartbeatWatch
{
  std::uint32_t last {0};
  int silent {0};                 // Polls since the counter last moved.

  bool poll (std::uint32_t beat) noexcept   // True if the counter has moved.
  {
    bool const moved = beat != last;
    last = beat;
    silent = moved ? 0 : silent + 1;
    return moved;
  }
};

#endif // QMAP_IPC_H
