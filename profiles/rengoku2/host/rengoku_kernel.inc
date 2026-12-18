// Rengoku II: the parts of the PSP kernel that SpongeBob never used. Included by
// spongebob_profile.cpp inside its anonymous namespace (it shares the thread
// table and the scheduler), right before install_spongebob_profile().
//
// - Semaphores and event flags, with real waiting: a thread that waits is parked
//   until another one signals, or until its timeout runs out.
// - Sleeping and waking threads, changing priorities, deleting threads.
// - VBlank interrupt handlers (the game counts frames there).
// - Asynchronous file reads (done at once; the "poll" then reports them done).
// - Small things: cache flushes, clock speeds, the UMD drive, the Sony modules in
//   USRDIR/DLL (the game loads them; here the HLE already does their work).

constexpr std::uint32_t kErrorUnknownThread = 0x80020198u;
constexpr std::uint32_t kErrorUnknownSema = 0x80020199u;
constexpr std::uint32_t kErrorUnknownEventFlag = 0x8002019Au;
constexpr std::uint32_t kErrorNotDormant = 0x800201A4u;
constexpr std::uint32_t kErrorSemaZero = 0x800201ADu;
constexpr std::uint32_t kErrorSemaOverflow = 0x800201AEu;
constexpr std::uint32_t kErrorEventFlagCondition = 0x800201AFu;
constexpr std::uint32_t kErrorEventFlagMulti = 0x800201B0u;
constexpr std::uint32_t kErrorEventFlagNoPattern = 0x800201B1u;
constexpr std::uint32_t kErrorIllegalMode = 0x80020195u;
constexpr std::uint32_t kErrorIllegalCount = 0x800201BDu;

struct KernelSema {
    std::string name;
    std::uint32_t attr{};
    std::int32_t count{};
    std::int32_t max{};
    std::vector<std::uint32_t> waiters;  // FIFO of thread uids (ThreadRecord::sema_need says how many each wants)
};
std::map<std::uint32_t, KernelSema> kernel_semas;

// Event flag wait modes (sceKernelWaitEventFlag's third argument).
constexpr std::uint32_t kFlagWaitOr = 0x01u;        // any of the bits (otherwise: all of them)
constexpr std::uint32_t kFlagClearAll = 0x10u;      // clear every bit when the wait ends
constexpr std::uint32_t kFlagClearPattern = 0x20u;  // clear the waited bits when the wait ends
constexpr std::uint32_t kFlagAttrMultiWait = 0x200u;

struct KernelEventFlag {
    std::string name;
    std::uint32_t attr{};
    std::uint32_t bits{};
    std::vector<std::uint32_t> waiters;  // FIFO of thread uids
};
std::map<std::uint32_t, KernelEventFlag> kernel_event_flags;

std::uint32_t next_sync_uid = 0x4000u;  // semaphores and event flags

ThreadRecord *thread_by_uid(std::uint32_t uid) {
    if (uid == 0u) uid = thread_table.current_uid;  // 0 = "the calling thread"
    const auto it = thread_table.threads.find(uid);
    return it != thread_table.threads.end() ? &it->second : nullptr;
}

// Let a parked thread run again; `result` is what its HLE call returns.
void make_ready(ThreadRecord &record, std::uint32_t result) {
    record.waiting_on_sema = 0u;
    record.waiting_on_flag = 0u;
    record.sleeping = false;
    record.wake_at_us = 0u;
    record.timeout_ptr = 0u;
    record.context.gpr[2] = result;
    record.state = ThreadState::Ready;
    thread_table.ready_queue.push_back(record.uid);
}

// Park the calling thread (it resumes after the HLE call) and run another one.
// `timeout_ptr` is the guest's SceUInt* (0 = wait forever).
void park_current(psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx, std::uint32_t timeout_ptr) {
    ThreadRecord *record = thread_by_uid(0u);
    if (record == nullptr) { ctx.set_gpr(2, 0u); return; }
    record->context = ctx;
    record->context.pc = ctx.gpr[31];
    record->state = ThreadState::Waiting;
    record->timeout_ptr = timeout_ptr;
    const std::uint32_t timeout_us = timeout_ptr != 0u ? rt.memory().load32(timeout_ptr) : 0u;
    record->wake_at_us = timeout_ptr != 0u ? virtual_time_us + std::max<std::uint32_t>(timeout_us, 1u) : 0u;
    (void)activate_next_thread(rt, ctx);
}

// Called by promote_expired_delays() when a timed wait runs out.
void cancel_sync_wait_on_timeout(std::uint32_t uid, ThreadRecord &record) {
    if (record.waiting_on_sema != 0u) {
        if (auto s = kernel_semas.find(record.waiting_on_sema); s != kernel_semas.end())
            std::erase(s->second.waiters, uid);
        record.waiting_on_sema = 0u;
        record.context.gpr[2] = kErrorWaitTimeout;
    }
    if (record.waiting_on_flag != 0u) {
        if (auto f = kernel_event_flags.find(record.waiting_on_flag); f != kernel_event_flags.end()) {
            std::erase(f->second.waiters, uid);
            if (record.flag_out_ptr != 0u && g_mutex_memory != nullptr)
                g_mutex_memory->store32(record.flag_out_ptr, f->second.bits);
        }
        record.waiting_on_flag = 0u;
        record.context.gpr[2] = kErrorWaitTimeout;
    }
}

// --- Semaphores --------------------------------------------------------------

// Hand the count to waiting threads, first come first served.
void wake_sema_waiters(KernelSema &sema) {
    while (!sema.waiters.empty()) {
        ThreadRecord *record = thread_by_uid(sema.waiters.front());
        if (record == nullptr || record->state != ThreadState::Waiting) {
            sema.waiters.erase(sema.waiters.begin());
            continue;
        }
        if (sema.count < record->sema_need) return;
        sema.count -= record->sema_need;
        sema.waiters.erase(sema.waiters.begin());
        make_ready(*record, 0u);
    }
}

void register_sema_hle(psprecomp::Runtime &rt) {
    // sceKernelCreateSema(name, attr, initial, max, options).
    rt.register_hle("ThreadManForUser", 0xD6DA4BA1u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            KernelSema sema;
            sema.name = ctx.gpr[4] != 0u ? rt.memory().read_c_string(ctx.gpr[4], 32u) : "sema";
            sema.attr = ctx.gpr[5];
            sema.count = static_cast<std::int32_t>(ctx.gpr[6]);
            sema.max = static_cast<std::int32_t>(ctx.gpr[7]);
            const std::uint32_t uid = next_sync_uid++;
            kernel_semas[uid] = std::move(sema);
            ctx.set_gpr(2, uid);
        });
    // sceKernelDeleteSema: waiters wake with WAIT_DELETE.
    rt.register_hle("ThreadManForUser", 0x28B6489Cu,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto it = kernel_semas.find(ctx.gpr[4]);
            if (it == kernel_semas.end()) { ctx.set_gpr(2, kErrorUnknownSema); return; }
            for (const std::uint32_t uid : it->second.waiters)
                if (ThreadRecord *record = thread_by_uid(uid); record != nullptr && record->state == ThreadState::Waiting)
                    make_ready(*record, kErrorWaitDelete);
            kernel_semas.erase(it);
            ctx.set_gpr(2, 0u);
        });
    // sceKernelSignalSema(uid, count).
    rt.register_hle("ThreadManForUser", 0x3F53E640u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto it = kernel_semas.find(ctx.gpr[4]);
            if (it == kernel_semas.end()) { ctx.set_gpr(2, kErrorUnknownSema); return; }
            KernelSema &sema = it->second;
            const auto add = static_cast<std::int32_t>(ctx.gpr[5]);
            if (sema.count + add - static_cast<std::int32_t>(sema.waiters.size()) > sema.max) {
                ctx.set_gpr(2, kErrorSemaOverflow);
                return;
            }
            sema.count += add;
            wake_sema_waiters(sema);
            ctx.set_gpr(2, 0u);
        });
    // sceKernelWaitSema / sceKernelWaitSemaCB (uid, count, timeout*).
    const auto wait_sema = [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        const auto it = kernel_semas.find(ctx.gpr[4]);
        if (it == kernel_semas.end()) { ctx.set_gpr(2, kErrorUnknownSema); return; }
        KernelSema &sema = it->second;
        const auto need = static_cast<std::int32_t>(ctx.gpr[5]);
        if (need <= 0 || need > sema.max) { ctx.set_gpr(2, kErrorIllegalCount); return; }
        if (sema.waiters.empty() && sema.count >= need) {
            sema.count -= need;
            ctx.set_gpr(2, 0u);
            return;
        }
        ThreadRecord *record = thread_by_uid(0u);
        if (record == nullptr || g_host_call_active) { ctx.set_gpr(2, kErrorWaitTimeout); return; }
        record->waiting_on_sema = ctx.gpr[4];
        record->sema_need = need;
        sema.waiters.push_back(record->uid);
        park_current(rt, ctx, ctx.gpr[6]);
    };
    rt.register_hle("ThreadManForUser", 0x4E3A1105u, wait_sema);
    rt.register_hle("ThreadManForUser", 0x6D212BACu, wait_sema);
    // sceKernelPollSema(uid, count): take it now or fail.
    rt.register_hle("ThreadManForUser", 0x58B1F937u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto it = kernel_semas.find(ctx.gpr[4]);
            if (it == kernel_semas.end()) { ctx.set_gpr(2, kErrorUnknownSema); return; }
            const auto need = static_cast<std::int32_t>(ctx.gpr[5]);
            if (need <= 0) { ctx.set_gpr(2, kErrorIllegalCount); return; }
            if (!it->second.waiters.empty() || it->second.count < need) { ctx.set_gpr(2, kErrorSemaZero); return; }
            it->second.count -= need;
            ctx.set_gpr(2, 0u);
        });
}

// --- Event flags -------------------------------------------------------------

bool event_flag_matches(std::uint32_t bits, std::uint32_t pattern, std::uint32_t mode) {
    return (mode & kFlagWaitOr) != 0u ? (bits & pattern) != 0u : (bits & pattern) == pattern;
}

// The bits a satisfied wait sees, then clear what its mode asks for.
std::uint32_t take_event_flag(KernelEventFlag &flag, std::uint32_t pattern, std::uint32_t mode) {
    const std::uint32_t seen = flag.bits;
    if ((mode & kFlagClearAll) != 0u) flag.bits = 0u;
    else if ((mode & kFlagClearPattern) != 0u) flag.bits &= ~pattern;
    return seen;
}

void wake_event_flag_waiters(KernelEventFlag &flag) {
    for (auto it = flag.waiters.begin(); it != flag.waiters.end();) {
        ThreadRecord *record = thread_by_uid(*it);
        if (record == nullptr || record->state != ThreadState::Waiting) { it = flag.waiters.erase(it); continue; }
        if (!event_flag_matches(flag.bits, record->flag_pattern, record->flag_mode)) { ++it; continue; }
        const std::uint32_t seen = take_event_flag(flag, record->flag_pattern, record->flag_mode);
        if (record->flag_out_ptr != 0u && g_mutex_memory != nullptr) g_mutex_memory->store32(record->flag_out_ptr, seen);
        it = flag.waiters.erase(it);
        make_ready(*record, 0u);
    }
}

void register_event_flag_hle(psprecomp::Runtime &rt) {
    // sceKernelCreateEventFlag(name, attr, bits, options).
    rt.register_hle("ThreadManForUser", 0x55C20A00u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            KernelEventFlag flag;
            flag.name = ctx.gpr[4] != 0u ? rt.memory().read_c_string(ctx.gpr[4], 32u) : "flag";
            flag.attr = ctx.gpr[5];
            flag.bits = ctx.gpr[6];
            const std::uint32_t uid = next_sync_uid++;
            kernel_event_flags[uid] = std::move(flag);
            ctx.set_gpr(2, uid);
        });
    // sceKernelDeleteEventFlag.
    rt.register_hle("ThreadManForUser", 0xEF9E4C70u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto it = kernel_event_flags.find(ctx.gpr[4]);
            if (it == kernel_event_flags.end()) { ctx.set_gpr(2, kErrorUnknownEventFlag); return; }
            for (const std::uint32_t uid : it->second.waiters)
                if (ThreadRecord *record = thread_by_uid(uid); record != nullptr && record->state == ThreadState::Waiting)
                    make_ready(*record, kErrorWaitDelete);
            kernel_event_flags.erase(it);
            ctx.set_gpr(2, 0u);
        });
    // sceKernelSetEventFlag(uid, bits): OR them in, wake whoever is satisfied.
    rt.register_hle("ThreadManForUser", 0x1FB15A32u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto it = kernel_event_flags.find(ctx.gpr[4]);
            if (it == kernel_event_flags.end()) { ctx.set_gpr(2, kErrorUnknownEventFlag); return; }
            it->second.bits |= ctx.gpr[5];
            wake_event_flag_waiters(it->second);
            ctx.set_gpr(2, 0u);
        });
    // sceKernelClearEventFlag(uid, bits): AND with the given bits.
    rt.register_hle("ThreadManForUser", 0x812346E4u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto it = kernel_event_flags.find(ctx.gpr[4]);
            if (it == kernel_event_flags.end()) { ctx.set_gpr(2, kErrorUnknownEventFlag); return; }
            it->second.bits &= ctx.gpr[5];
            ctx.set_gpr(2, 0u);
        });
    // sceKernelWaitEventFlag / CB (uid, pattern, mode, outBits*, timeout*).
    const auto wait_flag = [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        const auto it = kernel_event_flags.find(ctx.gpr[4]);
        if (it == kernel_event_flags.end()) { ctx.set_gpr(2, kErrorUnknownEventFlag); return; }
        KernelEventFlag &flag = it->second;
        const std::uint32_t pattern = ctx.gpr[5], mode = ctx.gpr[6], out = ctx.gpr[7];
        if (pattern == 0u) { ctx.set_gpr(2, kErrorEventFlagNoPattern); return; }
        if ((mode & ~0x31u) != 0u || (mode & 0x30u) == 0x30u) { ctx.set_gpr(2, kErrorIllegalMode); return; }
        if (event_flag_matches(flag.bits, pattern, mode)) {
            const std::uint32_t seen = take_event_flag(flag, pattern, mode);
            if (out != 0u) rt.memory().store32(out, seen);
            ctx.set_gpr(2, 0u);
            return;
        }
        if ((flag.attr & kFlagAttrMultiWait) == 0u && !flag.waiters.empty()) { ctx.set_gpr(2, kErrorEventFlagMulti); return; }
        ThreadRecord *record = thread_by_uid(0u);
        if (record == nullptr || g_host_call_active) { ctx.set_gpr(2, kErrorWaitTimeout); return; }
        record->waiting_on_flag = ctx.gpr[4];
        record->flag_pattern = pattern;
        record->flag_mode = mode;
        record->flag_out_ptr = out;
        flag.waiters.push_back(record->uid);
        park_current(rt, ctx, ctx.gpr[8]);
    };
    rt.register_hle("ThreadManForUser", 0x402FCF22u, wait_flag);
    rt.register_hle("ThreadManForUser", 0x328C546Au, wait_flag);
    // sceKernelPollEventFlag(uid, pattern, mode, outBits*).
    rt.register_hle("ThreadManForUser", 0x30FD48F0u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const auto it = kernel_event_flags.find(ctx.gpr[4]);
            if (it == kernel_event_flags.end()) { ctx.set_gpr(2, kErrorUnknownEventFlag); return; }
            const std::uint32_t pattern = ctx.gpr[5], mode = ctx.gpr[6], out = ctx.gpr[7];
            if (pattern == 0u) { ctx.set_gpr(2, kErrorEventFlagNoPattern); return; }
            if (!event_flag_matches(it->second.bits, pattern, mode)) {
                if (out != 0u) rt.memory().store32(out, it->second.bits);
                ctx.set_gpr(2, kErrorEventFlagCondition);
                return;
            }
            const std::uint32_t seen = take_event_flag(it->second, pattern, mode);
            if (out != 0u) rt.memory().store32(out, seen);
            ctx.set_gpr(2, 0u);
        });
}

// --- Threads -----------------------------------------------------------------

void remove_thread(std::uint32_t uid) {
    const auto it = thread_table.threads.find(uid);
    if (it == thread_table.threads.end()) return;
    release_stack(it->second.stack_base, it->second.stack_size);
    std::erase(thread_table.ready_queue, uid);
    thread_table.threads.erase(it);
}

void register_thread_extras_hle(psprecomp::Runtime &rt) {
    // sceKernelSleepThread / sceKernelSleepThreadCB: wait for a WakeupThread
    // (one sent earlier counts too).
    const auto sleep_thread = [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        ThreadRecord *record = thread_by_uid(0u);
        if (record == nullptr || g_host_call_active) { ctx.set_gpr(2, 0u); return; }
        if (record->wakeup_count > 0u) {
            --record->wakeup_count;
            ctx.set_gpr(2, 0u);
            return;
        }
        record->sleeping = true;
        park_current(rt, ctx, 0u);
    };
    rt.register_hle("ThreadManForUser", 0x9ACE131Eu, sleep_thread);
    rt.register_hle("ThreadManForUser", 0x82826F70u, sleep_thread);
    // sceKernelWakeupThread(uid).
    rt.register_hle("ThreadManForUser", 0xD59EAD2Fu,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            ThreadRecord *record = thread_by_uid(ctx.gpr[4]);
            if (record == nullptr) { ctx.set_gpr(2, kErrorUnknownThread); return; }
            if (record->state == ThreadState::Waiting && record->sleeping) make_ready(*record, 0u);
            else ++record->wakeup_count;
            ctx.set_gpr(2, 0u);
        });
    // sceKernelChangeThreadPriority(uid, priority).
    rt.register_hle("ThreadManForUser", 0x71BC9871u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            ThreadRecord *record = thread_by_uid(ctx.gpr[4]);
            if (record == nullptr) { ctx.set_gpr(2, kErrorUnknownThread); return; }
            if (ctx.gpr[5] != 0u) record->priority = ctx.gpr[5];
            ctx.set_gpr(2, 0u);
        });
    // sceKernelGetThreadExitStatus(uid).
    rt.register_hle("ThreadManForUser", 0x3B183E26u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            ThreadRecord *record = thread_by_uid(ctx.gpr[4]);
            if (record == nullptr) { ctx.set_gpr(2, kErrorUnknownThread); return; }
            ctx.set_gpr(2, record->state == ThreadState::Completed ? record->exit_status : kErrorNotDormant);
        });
    // sceKernelDeleteThread(uid): only a finished (or never started) thread.
    rt.register_hle("ThreadManForUser", 0x9FA03CD3u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            ThreadRecord *record = thread_by_uid(ctx.gpr[4]);
            if (record == nullptr || record->uid == thread_table.current_uid) { ctx.set_gpr(2, kErrorUnknownThread); return; }
            remove_thread(record->uid);
            ctx.set_gpr(2, 0u);
        });
    // sceKernelTerminateDeleteThread(uid): stop another thread wherever it is.
    rt.register_hle("ThreadManForUser", 0x383F7BCCu,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            ThreadRecord *record = thread_by_uid(ctx.gpr[4]);
            if (record == nullptr || record->uid == thread_table.current_uid) { ctx.set_gpr(2, kErrorUnknownThread); return; }
            const std::uint32_t uid = record->uid;
            for (auto &[id, sema] : kernel_semas) std::erase(sema.waiters, uid);
            for (auto &[id, flag] : kernel_event_flags) std::erase(flag.waiters, uid);
            for (auto &[id, mutex] : kernel_mutexes) std::erase(mutex.waiters, uid);
            wake_thread_end_waiters(rt, uid, 0x800201ACu);  // SCE_KERNEL_ERROR_THREAD_TERMINATED
            remove_thread(uid);
            ctx.set_gpr(2, 0u);
        });
    // sceKernelChangeCurrentThreadAttr, sceKernelDeleteCallback: nothing to do.
    rt.register_hle("ThreadManForUser", 0xEA748E31u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0u); });
    rt.register_hle("ThreadManForUser", 0xEDBA5844u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0u); });
    // sceKernelFreeFpl (the PSP's NID; SpongeBob's table had another one).
    rt.register_hle("ThreadManForUser", 0xF6414A71u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const auto it = fpl_pools.find(ctx.gpr[4]);
            if (it == fpl_pools.end()) { ctx.set_gpr(2, 0x8002019Fu); return; }  // UNKNOWN_FPLID
            if (ctx.gpr[5] != 0u) it->second.free_list.push_back(ctx.gpr[5]);
            ctx.set_gpr(2, 0u);
        });
}

// --- Files: asynchronous reads -----------------------------------------------

// The PSP reads in the background and the game polls for the result. Here the
// read happens at once and the poll finds it finished.
std::unordered_map<std::int32_t, std::int64_t> async_results;

void register_async_io_hle(psprecomp::Runtime &rt) {
    // sceIoReadAsync(fd, buffer, size).
    rt.register_hle("IoFileMgrForUser", 0xA0B5A7C2u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            const auto fd = static_cast<std::int32_t>(ctx.gpr[4]);
            const auto it = file_table.files.find(fd);
            if (it == file_table.files.end()) { ctx.set_gpr(2, 0x80020323u); return; }  // BADF
            std::uint8_t *guest = rt.memory().raw_pointer(ctx.gpr[5], ctx.gpr[6]);
            std::int64_t result = 0;
            if (guest != nullptr) {
                it->second.read(reinterpret_cast<char *>(guest), static_cast<std::streamsize>(ctx.gpr[6]));
                result = std::max<std::streamsize>(it->second.gcount(), 0);
                it->second.clear();
            }
            async_results[fd] = result;
            ctx.set_gpr(2, 0u);
        });
    // sceIoPollAsync / sceIoWaitAsync / sceIoWaitAsyncCB (fd, result*): 0 = done.
    const auto async_done = [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
        const auto fd = static_cast<std::int32_t>(ctx.gpr[4]);
        const auto it = async_results.find(fd);
        if (it == async_results.end()) {
            ctx.set_gpr(2, file_table.files.contains(fd) ? 1u : 0x80020323u);  // 1 = nothing pending
            return;
        }
        if (ctx.gpr[5] != 0u) {
            const auto value = static_cast<std::uint64_t>(it->second);
            rt.memory().store32(ctx.gpr[5], static_cast<std::uint32_t>(value));
            rt.memory().store32(ctx.gpr[5] + 4u, static_cast<std::uint32_t>(value >> 32u));
        }
        async_results.erase(it);
        ctx.set_gpr(2, 0u);
    };
    rt.register_hle("IoFileMgrForUser", 0x3251EA56u, async_done);
    rt.register_hle("IoFileMgrForUser", 0xE23EEC33u, async_done);
    rt.register_hle("IoFileMgrForUser", 0x35DBD746u, async_done);
}

// --- VBlank interrupt handlers -----------------------------------------------

// The game hangs a function on the PSP's VBlank interrupt (60 times a second)
// with sceKernelRegisterSubIntrHandler: Rengoku II counts frames there, and its
// fades and timers stand still without it. We call each enabled handler once per
// virtual VBlank, from the starvation hook (like a real interrupt: wherever the
// running thread happens to be).
constexpr std::uint32_t kVblankInterrupt = 30u;

struct VblankHandler {
    std::uint32_t function{};
    std::uint32_t argument{};
    bool enabled{};
};
std::map<std::uint32_t, VblankHandler> vblank_handlers;  // by sub-interrupt number
std::uint64_t vblank_interrupts_done = 0u;

void vblank_interrupt_tick(psprecomp::Runtime &rt, const psprecomp::AllegrexContext &ctx) {
    const std::uint64_t due = virtual_time_us / kVblankPeriodUs;
    if (vblank_interrupts_done >= due) return;
    // After a long jump of the clock, catch up on at most a few interrupts.
    vblank_interrupts_done = std::max(vblank_interrupts_done, due - std::min<std::uint64_t>(due, 4u));
    while (vblank_interrupts_done < due) {
        ++vblank_interrupts_done;
        for (const auto &[sub, handler] : vblank_handlers) {
            if (!handler.enabled || handler.function == 0u) continue;
            const GuestCallResult result = host_call_guest(rt, ctx, handler.function, {sub, handler.argument});
            static bool warned = false;
            if (!result.ok && !warned) {
                warned = true;
                std::cerr << "[intr] VBlank handler " << psprecomp::hex32(handler.function) << " failed\n";
            }
        }
    }
}

void register_interrupt_hle(psprecomp::Runtime &rt) {
    // sceKernelRegisterSubIntrHandler(interrupt, sub, function, argument).
    rt.register_hle("InterruptManager", 0xCA04A2B9u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            std::cerr << "[intr] register interrupt=" << ctx.gpr[4] << " sub=" << ctx.gpr[5] << " handler="
                      << psprecomp::hex32(ctx.gpr[6]) << " arg=" << psprecomp::hex32(ctx.gpr[7]) << "\n";
            if (ctx.gpr[4] == kVblankInterrupt) {
                VblankHandler &handler = vblank_handlers[ctx.gpr[5]];
                handler.function = ctx.gpr[6];
                handler.argument = ctx.gpr[7];
                vblank_interrupts_done = virtual_time_us / kVblankPeriodUs;
            }
            ctx.set_gpr(2, 0u);
        });
    // sceKernelReleaseSubIntrHandler(interrupt, sub).
    rt.register_hle("InterruptManager", 0xD61E6961u,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            if (ctx.gpr[4] == kVblankInterrupt) vblank_handlers.erase(ctx.gpr[5]);
            ctx.set_gpr(2, 0u);
        });
    // sceKernelEnableSubIntr(interrupt, sub).
    rt.register_hle("InterruptManager", 0xFB8E22ECu,
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            if (ctx.gpr[4] == kVblankInterrupt) vblank_handlers[ctx.gpr[5]].enabled = true;
            ctx.set_gpr(2, 0u);
        });
}

// --- Everything else ---------------------------------------------------------

void return_zero(psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 0u); }

void register_rengoku_misc_hle(psprecomp::Runtime &rt) {
    struct Nid { const char *library; std::uint32_t nid; };
    // Calls whose PSP work has no meaning here (cache flushes, LEDs, UMD drive
    // bookkeeping, interrupt sub-handlers) and that only need to succeed.
    static constexpr Nid kSucceed[] = {
        {"SysMemUserForUser", 0x7591C7DBu},  // sceKernelSetCompiledSdkVersion
        {"UtilsForUser", 0x6AD345D7u},       // sceKernelSetGPO
        {"UtilsForUser", 0xB435DEC5u},       // sceKernelDcacheWritebackInvalidateAll
        {"UtilsForUser", 0xBFA98062u},       // sceKernelDcacheInvalidateRange
        {"UtilsForUser", 0x34B9FA9Eu},       // sceKernelDcacheWritebackInvalidateRange
        {"sceCtrl", 0x6A2774F3u},            // sceCtrlSetSamplingCycle
        {"sceGe_user", 0xB448EC0Du},         // sceGeBreak
        {"sceUmdUser", 0x20628E6Fu},         // sceUmdGetErrorStat
        {"sceUmdUser", 0x4A9E5E29u},         // sceUmdWaitDriveStatCB
        {"sceUmdUser", 0xAEE7404Du},         // sceUmdRegisterUMDCallBack
        {"sceUmdUser", 0xBD2BDE07u},         // sceUmdUnRegisterUMDCallBack
        {"sceUmdUser", 0xE83742BAu},         // sceUmdDeactivate
        {"scePower", 0x843FBF43u},           // scePowerSetCpuClockFrequency
        {"scePower", 0xB8D7B3FBu},           // scePowerSetBusClockFrequency
        {"scePower", 0xD3075926u},           // scePowerIsLowBattery
        {"ModuleMgrForUser", 0x50F0C1ECu},   // sceKernelStartModule
        {"ModuleMgrForUser", 0xD675EBB8u},   // sceKernelSelfStopUnloadModule
    };
    for (const Nid &n : kSucceed) rt.register_hle(n.library, n.nid, &return_zero);

    rt.register_hle("scePower", 0xFDB5BFE9u,  // scePowerGetCpuClockFrequencyInt
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 333u); });
    rt.register_hle("scePower", 0xBD681969u,  // scePowerGetBusClockFrequencyInt
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) { ctx.set_gpr(2, 166u); });
    // sceImposeGetBatteryIconStatus(charging*, icon*): full, not charging.
    rt.register_hle("sceImpose", 0x8C943191u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            if (ctx.gpr[4] != 0u) rt.memory().store32(ctx.gpr[4], 0u);
            if (ctx.gpr[5] != 0u) rt.memory().store32(ctx.gpr[5], 3u);
            ctx.set_gpr(2, 0u);
        });
    // sceDmacMemcpy(dst, src, size): a real copy.
    rt.register_hle("sceDmac", 0x617F3FE6u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            std::uint8_t *dst = rt.memory().raw_pointer(ctx.gpr[4], ctx.gpr[6]);
            const std::uint8_t *src = rt.memory().raw_pointer(ctx.gpr[5], ctx.gpr[6]);
            if (dst != nullptr && src != nullptr && ctx.gpr[6] != 0u) std::memmove(dst, src, ctx.gpr[6]);
            note_vram_copy(ctx.gpr[4], ctx.gpr[6]);  // movies copy their pictures into the framebuffer
            ctx.set_gpr(2, 0u);
        });
    // sceKernelLoadModule(path, flags, options): the Sony modules in USRDIR/DLL
    // (audio/video codecs, fonts, SAS). Their work is done by the HLE, so loading
    // just hands back a module id.
    rt.register_hle("ModuleMgrForUser", 0x977DE386u,
        [](psprecomp::Runtime &rt, psprecomp::AllegrexContext &ctx) {
            static std::uint32_t next_module = 0x7000u;
            const std::string path = rt.memory().read_c_string(ctx.gpr[4], 256u);
            std::cerr << "[module] load \"" << path << "\" (HLE)\n";
            ctx.set_gpr(2, next_module++);
        });
}

// sceAudio calls SpongeBob never made. Rengoku II reserves a channel and then
// changes how many samples each output carries: ignoring that played only part
// of every block, so the music ran fast.
void register_audio_extras_hle(psprecomp::Runtime &rt) {
    rt.register_hle("sceAudio", 0xCB2E439Eu,  // sceAudioSetChannelDataLen(channel, samples)
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t channel = ctx.gpr[4], samples = ctx.gpr[5];
            if (channel >= 8u) { ctx.set_gpr(2, 0x80260003u); return; }
            if (!audio_channels[channel].reserved) { ctx.set_gpr(2, 0x80260001u); return; }
            if (samples == 0u || (samples & 63u) != 0u || samples > 65472u) { ctx.set_gpr(2, 0x80260006u); return; }
            static int logged = 0;
            if (logged++ < 8)
                std::cerr << "[audio] channel " << channel << " data length " << audio_channels[channel].sample_count
                          << " -> " << samples << "\n";
            audio_channels[channel].sample_count = samples;
            ctx.set_gpr(2, 0u);
        });
    rt.register_hle("sceAudio", 0x95FD0C2Du,  // sceAudioChangeChannelConfig(channel, format)
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t channel = ctx.gpr[4], format = ctx.gpr[5];
            if (channel >= 8u) { ctx.set_gpr(2, 0x80260003u); return; }
            if (format != 0u && format != 0x10u) { ctx.set_gpr(2, 0x80260007u); return; }
            audio_channels[channel].format = format;
            ctx.set_gpr(2, 0u);
        });
    rt.register_hle("sceAudio", 0xB7E1D8E7u,  // sceAudioChangeChannelVolume(channel, left, right)
        [](psprecomp::Runtime &, psprecomp::AllegrexContext &ctx) {
            const std::uint32_t channel = ctx.gpr[4];
            if (channel >= 8u) { ctx.set_gpr(2, 0x80260003u); return; }
            audio_channels[channel].left_volume = ctx.gpr[5];
            audio_channels[channel].right_volume = ctx.gpr[6];
            ctx.set_gpr(2, 0u);
        });
}

void register_rengoku_kernel_hle(psprecomp::Runtime &rt) {
    register_audio_extras_hle(rt);
    register_sema_hle(rt);
    register_event_flag_hle(rt);
    register_thread_extras_hle(rt);
    register_async_io_hle(rt);
    register_interrupt_hle(rt);
    register_atrac_hle(rt);  // rengoku_atrac.cpp: the music
    register_mpeg_hle(rt);   // rengoku_mpeg.cpp: the movies
    register_utility_hle(rt);  // rengoku_utility.cpp: keyboard and other dialogs
    register_font_hle(rt);     // rengoku_font.cpp: the PSP's fonts (Purgatorium Mode)
    register_rengoku_misc_hle(rt);
}
