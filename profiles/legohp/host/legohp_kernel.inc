// LEGO Harry Potter: Years 1-4 (ULUS-10500): the system calls that neither SpongeBob nor
// Rengoku II used. Included by spongebob_profile.cpp after rengoku_kernel.inc, inside its
// anonymous namespace, so it sees the thread table, the mutexes and the file table.

// --- Light mutexes (sceKernelCreateLwMutex & co) -------------------------------
//
// On the PSP a light mutex lives in a 32-byte "work area" in the game's own memory and the
// kernel is called only when two threads collide. Here each one is a kernel mutex
// (register_mutex_hle) whose id is kept in the work area, and the work area's count and
// owner are kept up to date for games that read them:
//   +0x00 lock count   +0x04 owner thread   +0x08 attributes   +0x0C waiting threads
//   +0x10 the kernel mutex's id
namespace lwmutex {
constexpr std::uint32_t kCount = 0x00u, kOwner = 0x04u, kAttr = 0x08u, kWaiting = 0x0Cu, kUid = 0x10u;
constexpr std::uint32_t kErrorNotFound = 0x800201CAu;  // SCE_KERNEL_ERROR_LWMUTEX_NOT_FOUND

// Mirror the kernel mutex into the work area after every change.
void sync(psprecomp::GuestMemory &mem, std::uint32_t workarea) {
    const auto it = kernel_mutexes.find(mem.load32(workarea + kUid));
    if (it == kernel_mutexes.end()) return;
    mem.store32(workarea + kCount, it->second.count);
    mem.store32(workarea + kOwner, it->second.owner);
    mem.store32(workarea + kWaiting, static_cast<std::uint32_t>(it->second.waiters.size()));
}

// Call one of the kernel mutex functions with the work area's mutex in a0. Count is in a1
// for all of them; LockMutex's timeout pointer stays in a2.
void forward(psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx, std::uint32_t nid) {
    const std::uint32_t workarea = ctx.gpr[4];
    if (workarea == 0u || !rt.memory().contains(workarea, 0x20u) ||
        !kernel_mutexes.contains(rt.memory().load32(workarea + kUid))) {
        ctx.set_gpr(2, kErrorNotFound);
        return;
    }
    ctx.gpr[4] = rt.memory().load32(workarea + kUid);
    rt.invoke_import("ThreadManForUser", nid, ctx);
    // A thread that blocked resumes later inside the kernel mutex; the work area is
    // synced again by whoever touches it next.
    sync(rt.memory(), workarea);
}
}  // namespace lwmutex

void register_lwmutex_hle(psprecomp::Runtime &rt) {
    // sceKernelCreateLwMutex(workarea, name, attr, initial_count, options).
    rt.register_hle("ThreadManForUser", 0x19CFF145u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t workarea = ctx.gpr[4];
            if (workarea == 0u || !rt.memory().contains(workarea, 0x20u)) { ctx.set_gpr(2, 0x800200D3u); return; }
            psprecomp::AllegrexContext call = ctx;  // sceKernelCreateMutex(name, attr, count, options)
            call.gpr[4] = ctx.gpr[5];
            call.gpr[5] = ctx.gpr[6];
            call.gpr[6] = ctx.gpr[7];
            call.gpr[7] = 0u;
            rt.invoke_import("ThreadManForUser", 0xB7D098C6u, call);
            const std::uint32_t uid = call.gpr[2];
            for (std::uint32_t i = 0u; i < 0x20u; i += 4u) rt.memory().store32(workarea + i, 0u);
            rt.memory().store32(workarea + lwmutex::kAttr, ctx.gpr[6]);
            rt.memory().store32(workarea + lwmutex::kUid, uid);
            lwmutex::sync(rt.memory(), workarea);
            ctx.set_gpr(2, 0u);
        });
    // sceKernelDeleteLwMutex(workarea).
    rt.register_hle("ThreadManForUser", 0x60107536u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t workarea = ctx.gpr[4];
            lwmutex::forward(rt, ctx, 0xF8170FBEu);
            if (workarea != 0u && rt.memory().contains(workarea, 0x20u)) rt.memory().store32(workarea + lwmutex::kUid, 0u);
        });
    // sceKernelLockLwMutex / LockLwMutexCB (workarea, count, timeout*).
    const auto lock = [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        lwmutex::forward(rt, ctx, 0xB011B11Fu);
    };
    rt.register_hle("Kernel_Library", 0xBEA46419u, lock);
    rt.register_hle("Kernel_Library", 0x1FC64E09u, lock);
    // sceKernelTryLockLwMutex_600(workarea, count).
    rt.register_hle("Kernel_Library", 0x37431849u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) { lwmutex::forward(rt, ctx, 0x0DDCD2C9u); });
    // sceKernelUnlockLwMutex(workarea, count).
    rt.register_hle("Kernel_Library", 0x15B6446Bu,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) { lwmutex::forward(rt, ctx, 0x6B30100Fu); });
}

// --- Threads and event flags ---------------------------------------------------

// The PSP's thread states, as sceKernelReferThreadStatus reports them.
std::uint32_t psp_thread_status(const ThreadRecord &record) {
    switch (record.state) {
    case ThreadState::Running: return 1u;
    case ThreadState::Ready: return 2u;
    case ThreadState::Waiting: return 4u;
    case ThreadState::Completed: return 16u;  // dormant
    }
    return 2u;
}

void register_legohp_thread_hle(psprecomp::Runtime &rt) {
    // sceKernelReferThreadStatus(uid, info*): uid 0 = the calling thread.
    rt.register_hle("ThreadManForUser", 0x17C1684Eu,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t uid = ctx.gpr[4] != 0u ? ctx.gpr[4] : thread_table.current_uid;
            const ThreadRecord *record = thread_by_uid(uid);
            const std::uint32_t info = ctx.gpr[5];
            if (record == nullptr) { ctx.set_gpr(2, kErrorUnknownThread); return; }
            auto &mem = rt.memory();
            if (info == 0u || !mem.contains(info, 4u)) { ctx.set_gpr(2, 0x800200D3u); return; }
            const std::uint32_t size = std::min<std::uint32_t>(mem.load32(info), 0x68u);
            if (!mem.contains(info, size)) { ctx.set_gpr(2, 0x800200D3u); return; }
            std::uint8_t out[0x68]{};
            const auto put = [&](std::uint32_t at, std::uint32_t value) {
                std::memcpy(out + at, &value, 4u);
            };
            put(0x00u, size);
            std::memcpy(out + 0x04u, record->name.c_str(), std::min<std::size_t>(record->name.size(), 31u));
            put(0x28u, psp_thread_status(*record));
            put(0x2Cu, record->entry);
            put(0x30u, record->stack_base);
            put(0x34u, record->stack_size);
            put(0x38u, record->context.gpr[28]);
            put(0x3Cu, record->priority);
            put(0x40u, record->priority);
            put(0x44u, record->state == ThreadState::Waiting ? (record->sleeping ? 1u : 2u) : 0u);  // sleep / delay
            put(0x4Cu, record->wakeup_count);
            put(0x50u, record->exit_status);
            for (std::uint32_t i = 4u; i < size; ++i) mem.store8(info + i, out[i]);
            ctx.set_gpr(2, 0u);
        });
    // sceKernelTerminateThread(uid): stop another thread; it stays (dormant) until deleted.
    rt.register_hle("ThreadManForUser", 0x616403BAu,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            ThreadRecord *record = thread_by_uid(ctx.gpr[4]);
            if (record == nullptr || record->uid == thread_table.current_uid) { ctx.set_gpr(2, kErrorUnknownThread); return; }
            const std::uint32_t uid = record->uid;
            for (auto &[id, sema] : kernel_semas) std::erase(sema.waiters, uid);
            for (auto &[id, flag] : kernel_event_flags) std::erase(flag.waiters, uid);
            for (auto &[id, mutex] : kernel_mutexes) std::erase(mutex.waiters, uid);
            std::erase(thread_table.ready_queue, uid);
            record->state = ThreadState::Completed;
            record->wake_at_us = 0u;
            record->waiting_on_thread = record->waiting_on_mutex = record->waiting_on_sema = record->waiting_on_flag = 0u;
            record->sleeping = false;
            record->exit_status = 0x800201ACu;  // SCE_KERNEL_ERROR_THREAD_TERMINATED
            wake_thread_end_waiters(rt, uid, 0x800201ACu);
            ctx.set_gpr(2, 0u);
        });
    // sceKernelWaitThreadEndCB: the same as sceKernelWaitThreadEnd (no callbacks here).
    rt.register_hle("ThreadManForUser", 0x840E8133u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            rt.invoke_import("ThreadManForUser", 0x278C0DF5u, ctx);
        });
    // sceKernelCheckCallback: no callbacks are pending, ever.
    rt.register_hle("ThreadManForUser", 0x349D6D6Cu,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0u); });
    // sceKernelReferEventFlagStatus(uid, info*).
    rt.register_hle("ThreadManForUser", 0xA66B0120u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const auto it = kernel_event_flags.find(ctx.gpr[4]);
            if (it == kernel_event_flags.end()) { ctx.set_gpr(2, kErrorUnknownEventFlag); return; }
            auto &mem = rt.memory();
            const std::uint32_t info = ctx.gpr[5];
            if (info == 0u || !mem.contains(info, 0x34u)) { ctx.set_gpr(2, 0x800200D3u); return; }
            for (std::uint32_t i = 4u; i < 0x34u; i += 4u) mem.store32(info + i, 0u);
            const std::string &name = it->second.name;
            for (std::size_t i = 0u; i < std::min<std::size_t>(name.size(), 31u); ++i)
                mem.store8(info + 4u + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(name[i]));
            mem.store32(info + 0x24u, it->second.attr);
            mem.store32(info + 0x28u, it->second.bits);  // initial pattern: not kept, the current one
            mem.store32(info + 0x2Cu, it->second.bits);
            mem.store32(info + 0x30u, static_cast<std::uint32_t>(it->second.waiters.size()));
            ctx.set_gpr(2, 0u);
        });
}

// --- Everything else -----------------------------------------------------------

void register_legohp_misc_hle(psprecomp::Runtime &rt) {
    const auto ok = [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0u); };
    rt.register_hle("SysMemUserForUser", 0x35669D4Cu, ok);  // sceKernelSetCompiledSdkVersion600_602
    // sceKernelGetThreadId, which this game imports from Kernel_Library.
    rt.register_hle("Kernel_Library", 0x293B45B8u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) { rt.invoke_import("ThreadManForUser", 0x293B45B8u, ctx); });
    rt.register_hle("sceCtrl", 0xA7144800u, ok);            // sceCtrlSetIdleCancelThreshold
    rt.register_hle("sceImpose", 0x967F6D4Au, ok);          // sceImposeSetBacklightOffTime
    rt.register_hle("scePower", 0xEBD177D6u, ok);           // scePowerSetClockFrequency
    rt.register_hle("scePower", 0x34F9C463u,                // scePowerGetPllClockFrequencyInt
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 222u); });
    // sceNetAdhocctlGetPeerInfo(mac, size, info*): nobody is around.
    rt.register_hle("sceNetAdhocctl", 0x8DB83FDCu,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0x80410B0Bu); });
    // sceKernelMemcpy(dst, src, size) / sceKernelMemset(dst, byte, size): return dst.
    rt.register_hle("Kernel_Library", 0x1839852Au,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t dst = ctx.gpr[4], src = ctx.gpr[5], size = ctx.gpr[6];
            std::uint8_t *to = rt.memory().raw_pointer(dst, size);
            const std::uint8_t *from = rt.memory().raw_pointer(src, size);
            if (size != 0u && to != nullptr && from != nullptr) std::memmove(to, from, size);
            ctx.set_gpr(2, dst);
        });
    rt.register_hle("Kernel_Library", 0xA089ECA4u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t dst = ctx.gpr[4], size = ctx.gpr[6];
            if (std::uint8_t *to = rt.memory().raw_pointer(dst, size); size != 0u && to != nullptr)
                std::memset(to, static_cast<int>(ctx.gpr[5] & 0xFFu), size);
            ctx.set_gpr(2, dst);
        });
    // sceIoLseekAsync(fd, offset, whence): seek now; sceIoWaitAsync then finds the new position.
    rt.register_hle("IoFileMgrForUser", 0x71B19E77u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const auto fd = static_cast<std::int32_t>(ctx.gpr[4]);
            if (!file_table.files.contains(fd)) { ctx.set_gpr(2, 0x80020323u); return; }  // BADF
            psprecomp::AllegrexContext call = ctx;
            rt.invoke_import("IoFileMgrForUser", 0x27EB27B8u, call);  // sceIoLseek, same arguments
            async_results[fd] = static_cast<std::int64_t>((static_cast<std::uint64_t>(call.gpr[3]) << 32u) | call.gpr[2]);
            ctx.set_gpr(2, 0u);
        });
    // The PSP's screenshot dialog (sceUtilityScreenshot*): not offered. Starting it fails,
    // so the game carries on without it.
    rt.register_hle("sceUtility", 0x0251B134u,  // sceUtilityScreenshotInitStart
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0x80110001u); });
    rt.register_hle("sceUtility", 0xD81957B7u, ok);  // sceUtilityScreenshotGetStatus: none
    rt.register_hle("sceUtility", 0xAB083EA9u, ok);  // sceUtilityScreenshotShutdownStart
    rt.register_hle("sceUtility", 0xF9E0008Cu, ok);  // sceUtilityScreenshotContStart
}

// --- Busy-waits the scheduler cannot see ---------------------------------------
//
// The threads here take turns (one runs until it blocks or the scheduler steps in at a
// dispatch boundary). A wait loop that the translator turned into a closed loop inside one
// function never reaches such a boundary, so the thread it waits for never runs: the game
// freezes. Each hook below replaces one such function: while the original would spin it
// gives the turn away and tries again later; once there is nothing to wait for it runs the
// original translated function unchanged.
namespace busywait {

// 0x088B0BB4 stops a worker thread when its last user lets go (after New Game, as the
// opening cutscene starts): count - 1, and at 0 (unless state bit 8 says it is already
// gone) "please stop" = 1, wait for the worker's "stopped" flag, then wait for the thread
// to end (0x08927B18) and free its two buffers. The worker never got to see "please stop".
constexpr std::uint32_t kStopWorker = 0x088B0BB4u;
constexpr std::uint32_t kUsers = 0x089DC858u;       // u32: users left
constexpr std::uint32_t kStopped = 0x089DC860u;     // u32: set by the worker once it stops
constexpr std::uint32_t kPleaseStop = 0x089DC864u;  // u32: set here
constexpr std::uint32_t kState = 0x089DC91Cu;       // bit 8: no worker to stop
psprecomp::Runtime::RecompiledFunction original_stop_worker = nullptr;

void stop_worker(psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
    psprecomp::GuestMemory &mem = rt.memory();
    const bool last_user = mem.load32(kUsers) == 1u;
    const bool has_worker = (mem.load32(kState) & 8u) == 0u;
    if (last_user && has_worker && mem.load32(kStopped) == 0u && !g_host_call_active) {
        mem.store32(kPleaseStop, 1u);
        ctx.pc = kStopWorker;  // come back to the start: nothing was changed but the request
        yield_current_thread(rt, ctx);
        return;
    }
    ctx.pc = kStopWorker;
    original_stop_worker(rt, ctx);
}

void install(psprecomp::Runtime &rt) {
    original_stop_worker = rt.function_at(kStopWorker);
    if (original_stop_worker != nullptr) rt.register_function(kStopWorker, &stop_worker, "legohp_stop_worker");
}
}  // namespace busywait

void register_legohp_kernel_hle(psprecomp::Runtime &rt) {
    register_lwmutex_hle(rt);
    register_legohp_thread_hle(rt);
    register_legohp_misc_hle(rt);
    busywait::install(rt);
}
