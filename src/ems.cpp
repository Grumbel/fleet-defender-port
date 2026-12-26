// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "machine.hpp"
#include <algorithm>
#include <iostream>

namespace fd {

// The four 16 KiB windows alias the backing pages directly. Programs can
// address one logical page through multiple slots or pass it to DOS for I/O.
unsigned Machine::map_page(unsigned slot, Mapping mapping) {
    if (slot >= mapped_.size())
        return 0x8b;
    if (mapping == mapped_[slot])
        return 0;
    const unsigned address = frame + slot * page_size;
    auto *data = memory_ + address;
    if (mapping.handle) {
        const auto it = allocations_.find(mapping.handle);
        if (it == allocations_.end())
            return 0x83;
        if (mapping.page >= it->second.data.size() / page_size)
            return 0x8a;
        data = it->second.data.data() + mapping.page * page_size;
    }
    check(uc_mem_unmap(uc_, address, page_size));
    check(uc_mem_map_ptr(uc_, address, page_size, UC_PROT_ALL, data));
    mapped_[slot] = mapping;
    return 0;
}

// INT 67h/57h takes two seven-byte addresses. Each is either a DOS
// segment:offset or an offset within a logical page of an EMS handle.
unsigned Machine::transfer_pages() {
    const auto request = linear(reg(UC_X86_REG_DS), reg(UC_X86_REG_SI));
    const unsigned size = peek16(request) | (unsigned(peek16(request + 2)) << 16);
    const auto operation = reg8(UC_X86_REG_AL);
    if (operation > 1)
        return 0x8f;
    if (size > 0x100000)
        return 0x96;
    if (!size)
        return 0;
    struct Region {
        std::uint32_t address = 0;
        std::uint8_t *expanded = nullptr;
    } regions[2];
    auto at = request + 4;
    for (auto &region : regions) {
        const auto kind = peek8(at);
        const auto handle = peek16(at + 1), offset = peek16(at + 3), page = peek16(at + 5);
        at += 7;
        if (!kind) {
            region.address = linear(page, offset);
            if (region.address + size > 0x100000)
                return 0xa2;
        } else if (kind == 1) {
            const auto it = allocations_.find(handle);
            if (it == allocations_.end())
                return 0x83;
            if (offset >= page_size)
                return 0x95;
            auto &data = it->second.data;
            const auto start = page * page_size + offset;
            if (start + size > data.size())
                return 0x93;
            region.expanded = data.data() + start;
        } else
            return 0x98;
    }
    auto load = [&](Region region) {
        if (region.expanded)
            return std::vector<std::uint8_t>(region.expanded, region.expanded + size);
        return read(region.address, size);
    };
    auto store = [&](Region region, std::span<const std::uint8_t> bytes) {
        if (region.expanded)
            std::ranges::copy(bytes, region.expanded);
        else
            write(region.address, bytes);
    };
    const auto source = load(regions[0]);
    if (operation == 1)
        store(regions[0], load(regions[1]));
    store(regions[1], source);
    return 0;
}

void Machine::int67() {
    const unsigned function = reg8(UC_X86_REG_AH);
    const unsigned bx = reg(UC_X86_REG_BX), dx = reg(UC_X86_REG_DX);
    if (config_.trace && function != 0x44 && function != 0x50)
        std::cerr << "INT67 " << describe_cpu() << '\n';
    unsigned status = 0;
    auto allocation = allocations_.find(dx);
    switch (function) {
    case 0x40: // manager status
        break;
    case 0x41:
        reg(UC_X86_REG_BX, frame >> 4);
        break;
    case 0x42:
        reg(UC_X86_REG_BX, free_pages_);
        reg(UC_X86_REG_DX, pages);
        break;
    case 0x43: {
        if (!bx || bx > free_pages_) {
            status = !bx ? 0x89 : bx > pages ? 0x87 : 0x88;
            break;
        }
        unsigned handle = 1;
        while (allocations_.contains(handle))
            ++handle;
        allocations_[handle].data.resize(bx * page_size);
        free_pages_ -= bx;
        reg(UC_X86_REG_DX, handle);
        break;
    }
    case 0x44:
        if (!dx && bx != 0xffff)
            status = 0x83;
        else
            status = map_page(reg8(UC_X86_REG_AL), bx == 0xffff ? Mapping{} : Mapping{dx, bx});
        break;
    case 0x45:
        if (allocation == allocations_.end())
            status = 0x83;
        else if (allocation->second.saved)
            status = 0x86;
        else {
            for (unsigned i = 0; i < mapped_.size(); ++i)
                if (mapped_[i].handle == dx)
                    map_page(i, {});
            free_pages_ += allocation->second.data.size() / page_size;
            allocations_.erase(allocation);
        }
        break;
    case 0x46:
        reg8(UC_X86_REG_AL, 0x40);
        break;
    case 0x47:
        if (allocation == allocations_.end())
            status = 0x83;
        else if (allocation->second.saved)
            status = 0x8d;
        else
            allocation->second.saved = mapped_;
        break;
    case 0x48:
        if (allocation == allocations_.end())
            status = 0x83;
        else if (!allocation->second.saved)
            status = 0x8e;
        else {
            auto &saved = allocation->second.saved;
            for (unsigned i = 0; !status && i < mapped_.size(); ++i)
                status = map_page(i, (*saved)[i]);
            saved.reset();
        }
        break;
    case 0x4b:
        reg(UC_X86_REG_BX, allocations_.size());
        break;
    case 0x4c:
        if (allocation == allocations_.end())
            status = 0x83;
        else
            reg(UC_X86_REG_BX, allocation->second.data.size() / page_size);
        break;
    case 0x50: { // Map multiple logical pages by slot or segment.
        const auto mode = reg8(UC_X86_REG_AL);
        auto at = linear(reg(UC_X86_REG_DS), reg(UC_X86_REG_SI));
        if (mode > 1)
            status = 0x8f;
        for (unsigned i = 0; !status && i < reg(UC_X86_REG_CX); ++i, at += 4) {
            unsigned page = peek16(at), slot = peek16(at + 2);
            if (mode == 1) {
                unsigned offset = slot * 16 - frame;
                if (offset % page_size) {
                    status = 0x8b;
                    break;
                }
                slot = offset / page_size;
            }
            // Handle zero denotes the original page frame.
            status = map_page(slot, page == 0xffff || !dx ? Mapping{} : Mapping{dx, page});
        }
        break;
    }
    case 0x51: { // Resize without losing existing logical pages.
        if (allocation == allocations_.end()) {
            status = 0x83;
            break;
        }
        auto &data = allocation->second.data;
        const auto available = free_pages_ + data.size() / page_size;
        if (bx > available) {
            status = bx > pages ? 0x87 : 0x88;
            break;
        }
        // No Unicorn mapping may outlive the storage behind it.
        const auto previous = mapped_;
        for (unsigned i = 0; i < mapped_.size(); ++i)
            if (mapped_[i].handle == dx)
                map_page(i, {});
        data.resize(bx * page_size);
        free_pages_ = available - bx;
        for (unsigned i = 0; i < mapped_.size(); ++i)
            if (previous[i].handle == dx && previous[i].page < bx)
                map_page(i, previous[i]);
        break;
    }
    case 0x54:
        if (reg8(UC_X86_REG_AL) == 2)
            reg(UC_X86_REG_BX, 255);
        else
            status = 0x8f;
        break;
    case 0x57:
        status = transfer_pages();
        break;
    default:
        log_once("unhandled EMS service");
        status = 0x84;
    }
    reg8(UC_X86_REG_AH, status);
}

} // namespace fd
