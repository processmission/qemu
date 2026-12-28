.. SPDX-License-Identifier: GPL-2.0-or-later

RK3588 NPU differential testing
===============================

These tools capture NPU memory and register operations on an RK3588 board,
replay them through qtest, and compare QEMU's results with hardware. They are
intended for developing and testing the RKNPU device model.

Capture supports the vendor rknpu and mainline Rocket drivers. To test a
workload, capture it on the board, export the recording as ``trace.json``
and ``data/*.bin``, then replay the trace on the host. Workloads specify
output ranges and comparison rules in ``checks.json``.

Running tests
-------------

With an aarch64 system build configured, build and run the checked-in
samples from the QEMU source directory::

  ninja -C build qemu-system-aarch64 tests/qtest/rknpu-difftest-test
  meson test -C build qtest-aarch64/rknpu-difftest-test --print-errorlogs

The samples cover FP16 matrix multiplication (``D = A * B``), fused DPU
addition (``D = A * B + C``), W4A4/W4A8 Split-K partials, and BF16/TF32
matrix multiplication. They compare tensors and completion registers
against recordings from an Orange Pi 5 Plus using vendor rknpu 0.9.6.
These tests run on the host without a board or guest image.

To replay a newly exported trace::

  build/tests/qtest/rknpu-difftest-test --trace /path/to/trace/trace.json \
      --qemu "$PWD/build/qemu-system-aarch64" --output /path/to/new-result

The new result directory contains ``result.json`` and actual output bytes.
The report lists comparisons, differences and maximum absolute/relative
errors. Execution errors include the operation index. QEMU diagnostics go
to stderr.

Exit status is 0 for a pass, 1 for differences and 2 for input, execution or
output errors. QEMU process or protocol failures abort the test.
``QTEST_QEMU_BINARY`` can supply the binary instead of ``--qemu``.
Use ``--validate-only`` instead of ``--output`` to check a trace's format
and data.

Capturing hardware
------------------

Copy ``board/`` to the board and run the capture commands from that
directory. `Example workloads`_ provides ready-to-run examples for each
driver.

Requirements
~~~~~~~~~~~~

Capture requires a C compiler, Python 3, root access to tracefs at
``/sys/kernel/tracing``, and a kernel with the following options enabled::

  CONFIG_TRACE_MMIO_ACCESS=y
  CONFIG_KPROBES=y
  CONFIG_KPROBE_EVENTS=y
  CONFIG_KPROBE_EVENTS_ON_NOTRACE=y
  CONFIG_KALLSYMS_ALL=y

Rebuild the kernel with these options if needed; capture uses unmodified
driver sources. The workload must use dynamically linked libc ioctl and
memory mapping calls.

Capture supports native GEM allocations with non-overlapping userspace
ioctl and memory mapping calls. Each context must use its original DRM
descriptor throughout its lifetime. External dma-buf imports and duplicated
or inherited descriptors are unsupported.

Run with exclusive access to the NPU: capture resets it before starting the
workload. Each run creates a new recording directory containing session
metadata (``session.json``), memory operations (``acquisition.jsonl``),
memory snapshots, MMIO and function traces (``kernel-trace.txt``), loss
statistics and workload logs. Retain the recording alongside the exported
trace for investigating differences.

Use ``--device`` to select the device to record. ``--timeout`` limits the
workload's running time in seconds (default: 60); reaching this limit stops
the workload and records session status 125. ``--buffer-kb`` sets the
per-CPU trace buffer size in KiB (default: 16384).

Vendor rknpu
~~~~~~~~~~~~

The adapter supports rknpu 0.9.6 synchronous submissions with cached,
uncached and write-combined mappings, including dma-buf handles exported
from native allocations. Mount debugfs at ``/sys/kernel/debug`` so capture
can read ``rknpu/version``.

This path was validated with the `Orange Pi Linux 6.1.57 tree
<https://github.com/orangepi-xunlong/linux-orangepi/tree/8c61367c5731e5e0a53006f0e702274c7c2351c8>`__.
Build against its UAPI headers in ``drivers/rknpu/include/`` and capture a
workload::

  cc -shared -fPIC -pthread -O2 -Wall -Wextra -Werror \
      -I/path/to/rknpu/include capture-rknpu.c -o capture-rknpu.so
  sudo python3 capture.py --output /path/to/new-capture \
      --preload ./capture-rknpu.so -- ./workload arguments...

Rocket
~~~~~~

The Rocket adapter uses ``/dev/accel/accel*`` and supports asynchronous jobs
with multiple tasks and separate address spaces per DRM context.

This path was validated with `Linux 7.3.8
<https://cdn.kernel.org/pub/linux/kernel/v7.x/linux-7.3.8.tar.xz>`__.
Build Rocket as a module and load it with ``modprobe rocket``. Install its
UAPI headers from the kernel source with
``make headers_install INSTALL_HDR_PATH=/path/to/headers``.

The Rocket path uses ``reset-rk3588`` to reset the NPU through the RK3588
CRU. Enable ``CONFIG_DEVMEM``, disable ``CONFIG_IO_STRICT_DEVMEM``, and allow
access to the CRU registers through ``/dev/mem``. Build the helper beside
``capture.py``.

Build the reset helper and capture adapter on the board::

  cc -O2 -Wall -Wextra -Werror reset-rk3588.c -o reset-rk3588
  cc -shared -fPIC -pthread -O2 -Wall -Wextra -Werror \
      -I/path/to/headers/include -I/path/to/headers/include/drm \
      capture-rocket.c -o capture-rocket.so
  sudo python3 capture.py --driver rocket --output /path/to/new-capture \
      --preload ./capture-rocket.so -- ./workload arguments...

Exporting a recording
---------------------

Copy the recording to the host. With Python 3.9 or newer, run from
``tests/rknpu/``::

  python3 export/export.py /path/to/capture /path/to/new-trace \
      --checks /path/to/capture/checks.json

The exporter produces ``trace.json`` and ``data/*.bin`` for the replay
command under `Running tests`_. Replay compares outputs and completion
status in the recorded operation order. Timing is determined by QEMU.

Example workloads
-----------------

The examples in ``board/workloads/`` check hardware output against a CPU
reference and write ``checks.json`` in the capture directory.

Open matmul library
~~~~~~~~~~~~~~~~~~~

``rknpu2-matmul.c`` uses
`rknpu2_matmul_open <https://github.com/happyme531/rknpu2_matmul_open>`__
(revision ``9535ae0c738b8629d76590eb9bc8d0ee27436513``).
With the library built on the board, compile from ``board/``::

  cc -std=gnu11 -O2 -march=armv8.2-a+fp16 \
      -I/path/to/rknpu2_matmul_open/include \
      workloads/rknpu2-matmul.c -L/path/to/rknpu2_matmul_open/build \
      -Wl,-rpath,/path/to/rknpu2_matmul_open/build \
      -lrk_npu_matmul -o rknpu2-matmul
  sudo python3 capture.py --output /path/to/new-matmul \
      --preload ./capture-rknpu.so -- ./rknpu2-matmul /path/to/new-matmul matmul

Use ``add`` instead of ``matmul`` for fused addition, ``D = A * B + C``.
``SAMPLE_M``, ``SAMPLE_CORE``, ``SAMPLE_REPEATS``, ``SAMPLE_UPDATE_INPUT``
and ``SAMPLE_MULTICORE`` select dimensions, cores and submission sequences.
Pass variables after ``--``, as ``env NAME=value ./rknpu2-matmul ...``.

Low-bit matmul
~~~~~~~~~~~~~~

``rknpu2-lowbit.c`` uses the same library revision. Build it with the include
and library paths above, omitting the FP16 compiler option. Its arguments
are ``a4|a8 M N K K_TILE``. It checks CPU-reduced results and writes
``checks.json`` to compare synchronized NPU outputs byte for byte. The
model uses zero-padded K32/N64 storage. The following reproduce the low-bit
fixtures::

  sudo python3 capture.py --output /path/to/w4a4 \
      --preload ./capture-rknpu.so -- ./rknpu2-lowbit a4 5 65 65 32
  sudo python3 capture.py --output /path/to/w4a8 \
      --preload ./capture-rknpu.so -- \
      env PANEL8=1 ./rknpu2-lowbit a8 9 65 65 32

BF16 and TF32 matmul
~~~~~~~~~~~~~~~~~~~

``rknpu2-float.c`` uses the same library and revision as the low-bit workload.
Build from ``board/``::

  cc -std=gnu11 -O2 -I/path/to/rknpu2_matmul_open/include \
      workloads/rknpu2-float.c -L/path/to/rknpu2_matmul_open/build \
      -Wl,-rpath,/path/to/rknpu2_matmul_open/build \
      -lrk_npu_matmul -o rknpu2-float

The arguments are ``bf16|tf32 DIRECTORY M N K LAYOUT``. Layout 0 selects
ordinary rows and layout 1 selects native atoms. These commands reproduce
the checked-in fixtures and write ``checks.json`` for export::

  sudo python3 capture.py --output /path/to/bf16 \
      --preload ./capture-rknpu.so -- \
      ./rknpu2-float bf16 /path/to/bf16 5 33 65 0
  sudo python3 capture.py --output /path/to/tf32 \
      --preload ./capture-rknpu.so -- \
      ./rknpu2-float tf32 /path/to/tf32 3 17 33 1

The inputs use exact binary fractions and the samples compare output bits
exactly. For boundary probes, use M=16, N=32, K=32, layout 1 and pass
``env PROBE=1`` before the program for signed zero, subnormal, extreme and
special values; ``PROBE=2`` checks half-way rounding and ``PROBE=3`` checks
overflow.
CBUF reuse and NaN probes must capture the preceding submissions that
initialize their state; a device reset retains CBUF contents.

RKNN Runtime
~~~~~~~~~~~~

``rknn-matmul.c`` uses the RKNN matmul C API with cached memory and was
tested with Runtime 1.4.0. Rockchip's `RK3588 SDK
<https://github.com/rockchip-linux/rknpu2/tree/4e2101af40a6cbe253eb680673846b7ec832a896/runtime/RK3588/Linux/librknn_api>`__
provides the headers in ``include/`` and the library in ``aarch64/``.
Use headers compatible with the installed runtime. The sample runs three
FP16-to-FP32 matmuls with changing inputs::

  cc -std=gnu11 -O2 -I/path/to/rknn/include \
      workloads/rknn-matmul.c -L/path/to/rknn/aarch64 \
      -Wl,-rpath,/path/to/rknn/aarch64 -lrknnrt -o rknn-matmul
  sudo python3 capture.py --output /path/to/new-rknn \
      --preload ./capture-rknpu.so -- ./rknn-matmul /path/to/new-rknn

Mesa Teflon
~~~~~~~~~~~

``teflon-conv.c`` uses the TensorFlow Lite C API with Mesa's Teflon delegate.
The accompanying ``teflon-conv.tflite`` model contains a UINT8 1x1
convolution with input and output shapes of 1x4x4x32. The example changes
inputs across three invocations and compares the results with TFLite's CPU
implementation.

Build `Teflon <https://docs.mesa3d.org/teflon.html>`__ with the Rocket Gallium
driver and the `TensorFlow Lite C library
<https://github.com/tensorflow/tensorflow/tree/v2.13.0/tensorflow/lite/c>`__
(tested with TFLite 2.13.0). With both libraries available on the board,
compile and run from ``board/``::

  cc -std=gnu11 -O2 -I/path/to/tensorflow \
      workloads/teflon-conv.c -L/path/to/tflite-build \
      -Wl,-rpath,/path/to/tflite-build -ltensorflowlite_c -ldl -o teflon-conv
  sudo python3 capture.py --driver rocket --output /path/to/new-teflon \
      --preload ./capture-rocket.so -- ./teflon-conv \
      workloads/teflon-conv.tflite /path/to/libteflon.so /path/to/new-teflon

Rocket UAPI
~~~~~~~~~~~

``rocket-relu.c`` generates inputs and register commands for FP16 ReLU on a
2x2x32 tensor and submits them directly through Rocket's UAPI. Build and
run from ``board/``::

  cc -std=gnu11 -O2 \
      -I/path/to/headers/include -I/path/to/headers/include/drm \
      workloads/rocket-relu.c -o rocket-relu
  sudo python3 capture.py --driver rocket --output /path/to/new-rocket \
      --preload ./capture-rocket.so -- \
      ./rocket-relu 1 1 1

The arguments are repetitions, jobs per submission and tasks per job.
``SAMPLE_CONTEXTS=3`` submits three independent contexts before waiting;
``SAMPLE_UPDATE_INPUT=1`` changes inputs each repetition;
``SAMPLE_RECREATE=1`` recreates contexts between repetitions.

Writing workloads
-----------------

``capture.py`` sets ``MFCP_CAPTURE_DIR`` to the recording directory and
``MFCP_NPU_DEVICE`` to the selected device path. Workloads can use these
variables to write ``checks.json`` and open the device; when using a
runtime, configure it to use the same device.

Output checks
~~~~~~~~~~~~~

A workload supplies ``checks.json`` to identify outputs and their comparison
rules. For example::

  {
    "version": 1,
    "checks": [{
      "submit": 1,
      "iova": 268435456,
      "spans": [[0, 256]],
      "compare": {"type": "f16", "atol": 0, "rtol": 0}
    }]
  }

``submit`` counts driver submissions starting at 1. ``iova`` identifies the
allocation base at that submission; ``buffer`` can select its acquisition ID
instead. Each span is an allocation-relative ``[offset, length]`` pair.
Spans are concatenated in the specified order. Optional ``label`` and
``tensor`` fields describe the output. References are extracted from the
recorded hardware output.

For vendor rknpu workloads, ``"sync_outputs": true`` selects all output
ranges recorded by ``MEM_SYNC_FROM_DEVICE`` after each completed submission
for exact byte comparison. Use this when the runtime owns the output buffers
and every synchronized range is suitable for comparison.

For Rocket, ``job`` and ``output`` select an entry in a submission's job
output list instead of using ``iova`` or ``buffer``. Both indices start at
0; ``job`` defaults to 0. For example, ``"submit": 1, "job": 0, "output": 0``
selects the first output of the first job in submission 1. Spans remain
relative to that buffer.

The default comparison is ``bytes``. Integer types (``u8``/``i8`` through
``u64``/``i64``) and ``bytes`` compare exactly. Floating-point types ``f16``,
``f32`` and ``f64`` use little-endian IEEE encodings and the rule
``abs(actual - expected) <= atol + rtol * abs(expected)``. Equal infinities
and signed zeros compare equal. NaNs compare equal when ``equal_nan`` is
true and both values are NaN.

CPU updates
~~~~~~~~~~~

For cached vendor buffers, the first mapping supplies initial contents.
``MEM_SYNC_TO_DEVICE`` calls record CPU updates and ``MEM_SYNC_FROM_DEVICE``
calls record output references. For Rocket, ``FINI_BO`` records CPU writes
and successful ``PREP_BO`` calls record synchronized outputs.

For uncached vendor buffers, describe CPU updates between submissions in
the top-level ``cpu_writes`` array. For example, an update to the first
64 bytes of a buffer before submission 2 is described by::

  "cpu_writes": [
    {"submit": 2, "iova": 268435456, "spans": [[0, 64]]}
  ]

For Rocket buffers previously written by the NPU, replace ``"submit": 2``
with ``"sequence": N``, where N is the ``seq`` value of the corresponding
FINI call in ``acquisition.jsonl``. Either form can use ``buffer`` in place
of ``iova``. Include writes even when they store the same bytes. Replay
updates these ranges and preserves QEMU's intermediate results elsewhere.

Driver timeouts
~~~~~~~~~~~~~~~

Rocket export supports successful jobs. For vendor rknpu, a final
single-core submission that times out without a delivered completion
interrupt can be exported after a successful recovery reset. Capture
records workload status 124 and the driver's errno for this case, separately
from the capture tool's ``--timeout`` limit. Use ``"checks": []`` to compare
the wait outcome and status before reset.

Adding samples
--------------

To include an exported trace as a regression sample, place its
``trace.json`` and ``data/`` in ``fixtures/<name>/`` and register it in
``tests/qtest/rknpu-difftest-test.c``::

  qtest_add_data_func("/rknpu-difftest/<name>", "<name>", test_fixture);

Include at least one comparison. Keep samples small and retain their
hardware provenance. The checked-in sample data, models and descriptors are
licensed under GPL-2.0-or-later.

Trace format
------------

The top-level object has ``format: "rk3588-npu-trace"``, ``version: 1``,
``initial_state: "reset"``, ``buffers`` and ``operations``. Optional
``provenance`` describes the source recording. Buffers declare a unique integer
``id`` and byte ``size``. Operations execute in array order:

* ``map``: ``space``, ``iova``, ``size``, ``buffer``, ``offset``,
  ``permissions`` (``r``, ``w`` or ``rw``). Mapping dimensions are 4 KiB
  aligned. Multiple IOVAs can refer to the same backing buffer.
* ``unmap``: ``space``, ``iova`` and ``size``.
* ``set-space``: select ``space`` for ``core`` (0, 1 or 2). Replay
  constructs Rockchip IOMMU page tables preserving recorded IOVAs.
* ``write-memory``: ``buffer``, ``offset`` and ``data``.
* ``write32``: MMIO ``address`` and ``value``.
* ``wait32``: MMIO ``address``, ``value``, ``mask`` and optional
  ``timeout_ms``.
* ``observe32``: the same fields, plus ``condition`` (``equal`` or
  ``not-equal``), ``expected`` (``matched`` or ``timeout``) and optional
  ``label``. This compares a wait outcome and continues execution.
  The timeout specifies the replay budget.
* ``check32``: MMIO ``address``, ``value``, ``mask`` and optional ``label``.
* ``check-memory``: ``buffer``, ``spans``, reference ``data`` and optional
  ``compare``, ``label`` and ``tensor``.

Data references contain ``file``, ``size`` and ``sha256``. File paths are
relative to the trace directory and checked before launching QEMU.
