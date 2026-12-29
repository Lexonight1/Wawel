# A device that writes memory: how to keep a driver task from using it against the system

Read on 2026-12-29, before deciding how a task that drives a device is kept from making
the device read or write memory the task was never given. Today such a task is trusted
with all of memory: a virtio device reads and writes wherever its driver's descriptors
say. The sources are in `papers/dma/`; `README.md` says where each came from. QEMU's
files are those of version 11.1.0, the version on the development host.

## What the kernels built on user-mode drivers do

**All of them rely on an IOMMU, and trust the driver where there is none.**

seL4, FAQ: "The formal verification of seL4 assumes that the MMU has complete control
over memory, which means the proof assumes that DMA is off." And: "You can still use DMA
devices safely, but you have to separately assure that they are well-behaved … In
practice, this means, drivers and hardware for DMA devices need to be trusted." And:
"There are unverified seL4 configurations with SystemMMU support on Arm and VT-d
extension support for x86. These extensions allow the kernel to restrict DMA and thereby
enable DMA devices with untrusted user-level drivers." Its manual (17.0.0, 8.2.3): "A
malicious or buggy device driver may, however, program the device to access or corrupt
memory that is not part of its address space … To mitigate this threat, seL4 provides
support for the IOMMU on Intel x86-based platforms."

NOVA (Steinberg and Kauer, EuroSys 2010): "If the platform does not include an IOMMU,
then any driver that performs DMA must be trusted, because it has access to the entire
memory of the system. On newer platforms that provide an IOMMU, the hypervisor restricts
the usage of DMA for drivers to regions of memory that have been explicitly delegated to
the driver."

Genode (Foundations 26.05, "Device drivers"): "Unfortunately, there is nothing to prevent
the driver from specifying any physical address to the device. A malicious driver could
misuse the device to read and manipulate all parts of the physical memory, including the
kernel. Consequently, device drivers and devices should ideally be trustworthy." What it
says is still gained without an IOMMU: "by encapsulating each driver in a dedicated
address space, classes of bugs that are unrelated to DMA remain confined in the driver
component." With one, a driver gets its DMA memory from one trusted component: "If a
device driver intends to use DMA, it allocates a new DMA buffer for a specific PCI device
at the platform driver" (base-nova), and "Since components allocate DMA buffers via the
platform driver, the latter sits in the perfect spot to manage DMA remapping tables for
its clients" (release 23.11).

MINIX 3 (Herder et al., "Fault isolation for device drivers", DSN 2009): "older PCs have
no means to protect against memory corruption by unauthorized direct memory access (DMA).
Our solution is to rely on IOMMU support." The rule its trusted IOMMU driver keeps: "A
driver that wants to use DMA needs to send a SETIOMMU request the trusted IOMMU driver …
Only DMA into the driver's own address space is allowed. Before setting up the IOMMU
tables the IOMMU driver verifies this requirement by checking the driver's memory map
through the UMAP kernel call. It also ensures that the memory is pinned." It names the
other way and sets it aside: "One way to prevent invalid DMA is to restrict a driver's I/O
capabilities to deny access to the motherboard's DMA controller used by ISA devices and
have a trusted DMA driver mediate all access attempts. However, this approach is
impractical for PCI devices using bus-mastering DMA".

**None of these sources describes a kernel that keeps a virtio device's transport to
itself and checks each address before the device sees it.** The nearest are MINIX's
mediating DMA driver, which it calls impractical for bus-mastering PCI devices, and
Genode's platform driver, which hands out the memory a device may use.

## What the emulator offers, machine by machine

An IOMMU exists for each of the three machines. **On none of them does it stand in front
of a device on the memory-mapped virtio transport**, which is what the RISC-V and ARM
machines' disk, keyboard and display use here.

* **The PC.** `qemu-options.hx`: "``-device intel-iommu[,option=...]`` This is only
  supported by ``-machine q35``, which will enable Intel VT-d emulation within the guest."
  Tried on the host: the default machine (`pc`, the one this system boots on) refuses the
  device, `q35` takes it.
* **virtio-iommu**, the one IOMMU offered on all three: "``-device
  virtio-iommu-pci[,option=...]`` This is only supported by ``-machine q35`` (x86_64) and
  ``-machine virt`` (ARM)." Its code refuses to exist without a PCI bus
  (`hw/virtio/virtio-iommu.c`: "VIRTIO-IOMMU is not attached to any PCI bus!"). A virtio
  device takes its view of memory from its transport (`hw/virtio/virtio-bus.c`:
  `vdev->dma_as = &address_space_memory; if (has_iommu) { … klass->get_dma_as …`), and
  only the PCI transport has one to give: `get_dma_as` occurs in `virtio-pci.c` and
  nowhere in `virtio-mmio.c`.
* **ARM.** `docs/system/arm/virt.rst`: "Setting the machine-specific option
  ``iommu=smmuv3`` causes QEMU to create a single, machine-wide SMMUv3 instance that
  applies to all devices in the PCIe topology."
* **RISC-V.** `docs/specs/riscv-iommu.rst`: "The emulation includes a PCI reference device
  (riscv-iommu-pci) and a platform bus device (riscv-iommu-sys)", and "QEMU IOMMU emulation
  can be used with mainline kernels for simple IOMMU PCIe support." In the device tree the
  machine writes, the `iommu-map` property is on the PCI host's node alone
  (`hw/riscv/virt.c`), as on ARM (`hw/arm/virt.c`); the `virtio_mmio` nodes get none.

Linux's device-tree binding does allow a memory-mapped virtio device behind an IOMMU
(`bindings/virtio/mmio.yaml`: "`iommus`: Required for devices making accesses thru an
IOMMU."), so the gap is the emulator's, not the transport's.

**What a virtio device does without the feature bit.** VIRTIO 1.3, on
VIRTIO_F_ACCESS_PLATFORM: "If this feature bit is set to 0, then the device has same
access to memory addresses supplied to it as the driver has. In particular, the device
will always use physical addresses matching addresses used by the driver … and can access
any address supplied to it by the driver." And for a driver: "If VIRTIO_F_ACCESS_PLATFORM
is not offered, then a driver MUST pass only physical addresses to the device."

Not fetched: QEMU's wiki page on VT-d (it answered with a challenge page); the ACPI
specification's chapter on the table that describes a virtio-iommu (only QEMU's code that
writes it was read).

## What follows for this system

Using an IOMMU under this emulator would mean, before any protection is gained: the PC on
another machine model (`q35`), the two other machines' devices on the PCI transport
(a PCI host bridge to find and drive on each, and a second virtio transport in the kernel
and in the driver tasks), and one IOMMU driver for each machine or the virtio one on all
three. It is the answer for real PCI hardware, and it is what every system above uses.

The other way is the one the sources do not describe for virtio and MINIX calls
impractical for PCI: the kernel keeps the device's transport and its queue, and a task
names the memory of each request by a capability it holds. This kernel already does that
for its disk: a task's buffer reaches the device only after it has been pinned through
the task's frame capability. Three things reach a virtio device from its driver and would
each have to pass the kernel: the queue's own addresses, written once to the device's
registers; the address in every request's descriptor; and, for the display alone, the
addresses inside one command (the list of frames that back the picture), which a check
of descriptors does not see.

## What was decided and built (2026-12-29)

The second way, for the virtio devices that tasks drive: the kernel keeps the transport
and the queue (`adapters/virtio/virtio_task_queue.c`), and an IOMMU is left for the day a
PCI device's driver is to leave the kernel. One thing in the paragraph above turned out
to decide the design: because a display's command carries addresses in its own bytes, the
kernel cannot stop at the descriptors. It reads that command, lets through only the
commands it knows, and writes every address in it itself. A kernel that mediates a
device has to know that device's protocol wherever the protocol carries an address or a
length; that is the price MINIX's authors called impractical for PCI devices in general,
and it is small for the two kinds of device driven here.
