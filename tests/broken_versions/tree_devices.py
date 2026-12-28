"""Broken versions of what a device-tree machine makes of its virtio transports: which the
kernel keeps as disks, which it offers to tasks, and what it does with one it cannot read.

Run it: python3 tests/broken_versions.py tests/broken_versions/tree_devices.py"""
TARGET = "test-tree-devices"
DEVICES = 'adapters/devicetree/tree_devices.c'
STORAGE = 'adapters/devicetree/tree_storage.c'
BROKEN = [
    # The devices for tasks.
    (DEVICES, 'a disk is offered to tasks',
     '        if (id == 0 || id == VIRTIO_DEVICE_BLOCK) continue;', '        if (id == 0) continue;'),
    (DEVICES, 'a transport with no device is offered',
     '        if (id == 0 || id == VIRTIO_DEVICE_BLOCK) continue;', '        if (id == VIRTIO_DEVICE_BLOCK) continue;'),
    (DEVICES, 'a device that cannot interrupt is offered',
     '        if (!machine_virtio_transport(fdt, parent, node, &registers, &line) || !line) continue;',
     '        if (!machine_virtio_transport(fdt, parent, node, &registers, &line)) continue;'),
    (DEVICES, 'what does not answer as a virtio transport is asked what it is',
     'reg_read(device, REG_MAGIC) == VIRTIO_MAGIC ? reg_read(device, REG_DEVICE_ID) : 0;',
     'reg_read(device, REG_DEVICE_ID);'),
    (DEVICES, 'the transport after the one last looked at is passed over',
     '        if (seen++ < *looked_at) continue;', '        if (seen++ <= *looked_at) continue;'),
    (DEVICES, 'the search never moves on',
     '        *looked_at = seen;\n', ''),
    (DEVICES, "a device is listed by its page, not by where its registers are",
     '        *out = (struct exo_device){EXO_DEVICE_VIRTIO_MMIO, line, registers};',
     '        *out = (struct exo_device){EXO_DEVICE_VIRTIO_MMIO, line, registers & ~0xFFFULL};'),
    (DEVICES, 'a device is listed without its line',
     '        *out = (struct exo_device){EXO_DEVICE_VIRTIO_MMIO, line, registers};',
     '        *out = (struct exo_device){EXO_DEVICE_VIRTIO_MMIO, 0, registers};'),
    # Where a transport's registers may be.
    (STORAGE, "a transport's registers must start a page",
     '*registers % sizeof(uint32_t) == 0;', '*registers % ARCH_PAGE_SIZE == 0;'),
    (STORAGE, 'registers no word starts at are read',
     '    return *registers && *registers < USER_CODE_BASE && *registers % sizeof(uint32_t) == 0;',
     '    return *registers && *registers < USER_CODE_BASE;'),
    (STORAGE, 'registers the kernel has not mapped are read',
     '    return *registers && *registers < USER_CODE_BASE && *registers % sizeof(uint32_t) == 0;',
     '    return *registers && *registers % sizeof(uint32_t) == 0;'),
    # The kernel's disks.
    (STORAGE, 'a transport that could not be examined is not counted against the boot',
     '        block_candidates_mark_incomplete();\n', ''),
    (STORAGE, 'a disk the driver cannot drive is passed over',
     '        block_report_uninspectable();\n', ''),
    (STORAGE, 'a ninth disk is kept where there is room for eight',
     ' || disk_count == BLOCK_MAX_CANDIDATES) {', ') {'),
    (STORAGE, "a disk's interrupt line is not kept",
     '        disk_lines[disk_count] = line;\n', ''),
    (STORAGE, 'a search does not start from no disks',
     '    disk_count = 0;\n', ''),
    # The boot disk's interrupt.
    (STORAGE, 'a second disk may take the interrupt over',
     '    if (irq_disk || !line) return false;', '    if (!line) return false;'),
    (STORAGE, 'a disk without a line is put on interrupts',
     '    if (irq_disk || !line) return false;', '    if (irq_disk) return false;'),
    (STORAGE, 'a disk whose line was refused is left listening',
     '    irq_disk = 0;\n    irq_line = 0;\n    return false;', '    return false;'),
    (STORAGE, "any line is taken for the disk's",
     '    if (!line || line != irq_line) return false;', '    if (!line) return false;'),
    (STORAGE, 'no line at all is taken for the disk that has none',
     '    if (!line || line != irq_line) return false;', '    if (line != irq_line) return false;'),
]
