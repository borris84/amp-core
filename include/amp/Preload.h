/**
 * Copyright (C) 2025, Bruce MacKinnon KC1FSZ
 * Copyright (C) 2026, Patrick Perdue, N2DYI
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#pragma once

#ifdef __linux__
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <cstdint>
#endif

namespace kc1fsz {
    namespace amp {

/**
 * Reads all of the program and its libraries into memory now. Otherwise each part is read when
 * it is first used, which can take many ms from an SD card, in the middle of the audio.
 * @returns How much it was (bytes), 0 if this can't be done here.
 */
inline unsigned long preloadProgram() {
    unsigned long total = 0;
#if defined(__linux__) && defined(MADV_POPULATE_READ)
    dl_iterate_phdr([](struct dl_phdr_info* info, size_t, void* arg) {
        const uintptr_t page = (uintptr_t)sysconf(_SC_PAGESIZE);
        for (int i = 0; i < info->dlpi_phnum; i++) {
            const auto& h = info->dlpi_phdr[i];
            if (h.p_type != PT_LOAD || !(h.p_flags & PF_R))
                continue;
            const uintptr_t start = (info->dlpi_addr + h.p_vaddr) & ~(page - 1);
            const uintptr_t end = (info->dlpi_addr + h.p_vaddr + h.p_memsz + page - 1) & ~(page - 1);
            if (madvise((void*)start, end - start, MADV_POPULATE_READ) == 0)
                *(unsigned long*)arg += end - start;
        }
        return 0;
    }, &total);
#endif
    return total;
}

    }
}
