#if RT_CPU_PPC
#include <math.h>
#include <time.h>
#include <string.h>
#include "runtime.h"
#include "qd.h"
#include "palette.h"

extern void t_FrameRoundRect(uint32_t);
extern void t_NewCWindow(uint32_t);
extern void t_GetNewCWindow(uint32_t);
extern void t_GetNewWindow(uint32_t);
extern void t_TENew(uint32_t);
extern void t_FrameOval(uint32_t);
extern void t_InvertRgn(uint32_t);
extern void t_SetDItem(uint32_t);
extern void t_GetDItem(uint32_t);
extern void t_SetIText(uint32_t);
extern void t_GetIText(uint32_t);
extern void t_SelIText(uint32_t);
extern void t_SetCtlValue(uint32_t);
extern void t_GetCtlValue(uint32_t);
extern void t_SetCtlMax(uint32_t);
extern void t_SetCTitle(uint32_t);
extern void t_SndDoCommand(uint32_t);
extern void t_SndDoImmediate(uint32_t);
extern void t_GetResource(uint32_t);
extern void t_ClosePort(uint32_t);
extern void t_CloseCPort(uint32_t);
extern void t_GetDblTime(uint32_t);
extern void t_Delay(uint32_t);
extern void t_FlushEvents(uint32_t);
extern void t_AddDrive(uint32_t);
extern void t_Allocate(uint32_t);
extern void t_CompactMem(uint32_t);
extern void t_Control(uint32_t);
extern void t_Dequeue(uint32_t);
extern void t_Launch(uint32_t);
extern void t_Eject(uint32_t);
extern void t_EmptyHandle(uint32_t);
extern void t_Enqueue(uint32_t);
extern void t_FreeMem(uint32_t);
extern void t_GetHandleSize(uint32_t);
extern void t_GetOSEvent(uint32_t);
extern void t_GetPtrSize(uint32_t);
extern void t_GetTrapAddress(uint32_t);
extern void t_HandAndHand(uint32_t);
extern void t_HClrRBit(uint32_t);
extern void t_HNoPurge(uint32_t);
extern void t_HPurge(uint32_t);
extern void t_HSetRBit(uint32_t);
extern void t_KillIO(uint32_t);
extern void t_MaxBlock(uint32_t);
extern void t_MaxMem(uint32_t);
extern void t_MoveHHi(uint32_t);
extern void t_NewEmptyHandle(uint32_t);
extern void t_PostEvent(uint32_t);
extern void t_PtrAndHand(uint32_t);
extern void t_PtrToHand(uint32_t);
extern void t_PtrToXHand(uint32_t);
extern void t_PurgeSpace(uint32_t);
extern void t_ReadDateTime(uint32_t);
extern void t_ReallocHandle(uint32_t);
extern void t_RecoverHandle(uint32_t);
extern void t_RelString(uint32_t);
extern void t_SecondsToDate(uint32_t);
extern void t_SetDateTime(uint32_t);
extern void t_SetHandleSize(uint32_t);
extern void t_SetPtrSize(uint32_t);
extern void t_StackSpace(uint32_t);
extern void t_Status(uint32_t);
extern void t_SwapMMUMode(uint32_t);
extern void t_SysEnvirons(uint32_t);
extern void t_SysError(uint32_t);
extern void t_ZoneStub(uint32_t);
extern void t_CacheFlush(uint32_t);
extern uint32_t fixmath_x2fix(long double x);
extern uint16_t fix_to_small_fract(uint32_t fixed);
extern uint32_t fixmath_x2frac(long double x);


void ppc_custom_atan(void) { ppc_fs(1, atan(ppc_fd(1))); }
void ppc_custom_cos(void) { ppc_fs(1, cos(ppc_fd(1))); }
void ppc_custom_sqrt(void) { ppc_fs(1, sqrt(ppc_fd(1))); }
void ppc_custom_tan(void) { ppc_fs(1, tan(ppc_fd(1))); }
void ppc_custom_sin(void) { ppc_fs(1, sin(ppc_fd(1))); }
void ppc_custom_atan2(void) { ppc_fs(1, atan2(ppc_fd(1), ppc_fd(2))); }
void ppc_custom_Fix2X(void) { ppc_fs(1, (double)(int32_t)ppc.r[3] / 65536.0); }
void ppc_custom_X2Fix(void) { ppc.r[3] = fixmath_x2fix(ppc_fd(1)); }
void ppc_custom_Frac2X(void) { ppc_fs(1, (double)(int32_t)ppc.r[3] / 1073741824.0); }
void ppc_custom_X2Frac(void) { ppc.r[3] = fixmath_x2frac(ppc_fd(1)); }

void ppc_custom_SndSoundManagerVersion(void) { ppc.r[3] = SOUND_VERSION; }

void ppc_custom_NewPtr(void) {
    ppc.r[3] = mm_new_ptr(ppc.r[3]);
}
void ppc_custom_NewPtrClear(void) {
    uint32_t n = ppc.r[3], p = mm_new_ptr(n);
    if (p) memset(mem + p, 0, n);
    ppc.r[3] = p;
}
void ppc_custom_DisposePtr(void) {
    mm_dispose_ptr(ppc.r[3]);
}
void ppc_custom_NewHandle(void) {
    ppc.r[3] = mm_new_handle(ppc.r[3]);
}
void ppc_custom_DisposeHandle(void) {
    mm_dispose_handle(ppc.r[3]);
}
void ppc_custom_HLock(void) {
    uint32_t h = ppc.r[3];
    mm_set_state(h, (uint8_t)(mm_get_state(h) | 0x80));
    mm_set_err(0);
}
void ppc_custom_HUnlock(void) {
    uint32_t h = ppc.r[3];
    mm_set_state(h, (uint8_t)(mm_get_state(h) & ~0x80));
    mm_set_err(0);
}
void ppc_custom_HGetState(void) {
    ppc.r[3] = mm_get_state(ppc.r[3]) & 0xFF;
    mm_set_err(0);
}
void ppc_custom_HSetState(void) {
    uint32_t h = ppc.r[3], st = ppc.r[4];
    uint8_t old = mm_get_state(h);
    mm_set_state(h, (uint8_t)st);
    mm_set_err(0);
    ppc.r[3] = old;
}
void ppc_custom_MaxApplZone(void) {}
void ppc_custom_MoreMasters(void) {}
void ppc_custom_MemError(void) {
    ppc.r[3] = (uint32_t)(int32_t)(int16_t)RD16(LM_MemErr);
}
void ppc_custom_HandToHand(void) {
    uint32_t hp = ppc.r[3];
    uint32_t h = hp ? RD32(hp) : 0;
    if (!h) { ppc.r[3] = (uint32_t)(int32_t)paramErr; return; }
    uint32_t n = mm_handle_size(h);
    uint32_t nh = mm_new_handle(n);
    if (!nh) { ppc.r[3] = (uint32_t)(int32_t)memFullErr; return; }
    if (n) memcpy(mem + RD32(nh), mem + RD32(h), n);
    WR32(hp, nh);
    ppc.r[3] = 0;
}
void ppc_custom_BlockMove(void) {
    uint32_t src = ppc.r[3], dst = ppc.r[4], n = ppc.r[5];
    if ((int32_t)n > 0) memmove(mem + (dst & ADDR_MASK), mem + (src & ADDR_MASK), n);
}

static void call_register_trap(void (*trap)(uint32_t), uint32_t op, uint32_t a0, uint32_t d0) {
    cpu.a[0] = a0;
    cpu.d[0] = d0;
    trap(op);
}
static uint32_t os_error_in_d0(void) { return (uint32_t)(int32_t)(int16_t)cpu.d[0]; }
static uint32_t size_in_d0(void) { return (int32_t)cpu.d[0] < 0 ? 0 : cpu.d[0]; }

void ppc_custom_NewPtrSys(void) { ppc_custom_NewPtr(); }
void ppc_custom_NewPtrSysClear(void) { ppc_custom_NewPtrClear(); }
void ppc_custom_NewHandleSys(void) { ppc_custom_NewHandle(); }
void ppc_custom_NewHandleClear(void) {
    uint32_t size = ppc.r[3], handle = mm_new_handle(size);
    if (handle) memset(mem + deref(handle), 0, size);
    ppc.r[3] = handle;
}
void ppc_custom_NewHandleSysClear(void) { ppc_custom_NewHandleClear(); }
void ppc_custom_NewEmptyHandle(void) {
    call_register_trap(t_NewEmptyHandle, 0, 0, 0);
    ppc.r[3] = cpu.a[0];
}
void ppc_custom_GetHandleSize(void) {
    call_register_trap(t_GetHandleSize, 0, ppc.r[3], 0);
    ppc.r[3] = size_in_d0();
}
void ppc_custom_SetHandleSize(void) { call_register_trap(t_SetHandleSize, 0, ppc.r[3], ppc.r[4]); }
void ppc_custom_GetPtrSize(void) {
    call_register_trap(t_GetPtrSize, 0, ppc.r[3], 0);
    ppc.r[3] = size_in_d0();
}
void ppc_custom_SetPtrSize(void) { call_register_trap(t_SetPtrSize, 0, ppc.r[3], ppc.r[4]); }
void ppc_custom_EmptyHandle(void) { call_register_trap(t_EmptyHandle, 0, ppc.r[3], 0); }
void ppc_custom_ReallocateHandle(void) { call_register_trap(t_ReallocHandle, 0, ppc.r[3], ppc.r[4]); }
void ppc_custom_ReallocHandle(void) { ppc_custom_ReallocateHandle(); }
void ppc_custom_RecoverHandle(void) {
    call_register_trap(t_RecoverHandle, 0, ppc.r[3], 0);
    ppc.r[3] = cpu.a[0];
}
void ppc_custom_HPurge(void) { call_register_trap(t_HPurge, 0, ppc.r[3], 0); }
void ppc_custom_HNoPurge(void) { call_register_trap(t_HNoPurge, 0, ppc.r[3], 0); }
void ppc_custom_HSetRBit(void) { call_register_trap(t_HSetRBit, 0, ppc.r[3], 0); }
void ppc_custom_HClrRBit(void) { call_register_trap(t_HClrRBit, 0, ppc.r[3], 0); }
void ppc_custom_MoveHHi(void) { call_register_trap(t_MoveHHi, 0, ppc.r[3], 0); }
void ppc_custom_HLockHi(void) { ppc_custom_HLock(); }
void ppc_custom_FreeMem(void) {
    call_register_trap(t_FreeMem, 0, 0, 0);
    ppc.r[3] = cpu.d[0];
}
void ppc_custom_MaxBlock(void) {
    call_register_trap(t_MaxBlock, 0, 0, 0);
    ppc.r[3] = cpu.d[0];
}
void ppc_custom_MaxMem(void) {
    uint32_t grow = ppc.r[3];
    call_register_trap(t_MaxMem, 0, 0, 0);
    if (grow) WR32(grow, cpu.a[0]);
    ppc.r[3] = cpu.d[0];
}
void ppc_custom_CompactMem(void) {
    call_register_trap(t_CompactMem, 0, 0, ppc.r[3]);
    ppc.r[3] = cpu.d[0];
}
void ppc_custom_PurgeSpace(void) {
    uint32_t total = ppc.r[3], contiguous = ppc.r[4];
    call_register_trap(t_PurgeSpace, 0, 0, 0);
    if (total) WR32(total, cpu.d[0]);
    if (contiguous) WR32(contiguous, cpu.a[0]);
}
void ppc_custom_PurgeMem(void) { mm_set_err(noErr); }
void ppc_custom_ReserveMem(void) { mm_set_err(noErr); }
void ppc_custom_ResrvMem(void) { mm_set_err(noErr); }
void ppc_custom_SetGrowZone(void) { mm_set_err(noErr); }
void ppc_custom_SetApplLimit(void) { mm_set_err(noErr); }
void ppc_custom_InitZone(void) { mm_set_err(noErr); }
void ppc_custom_InitApplZone(void) { mm_set_err(noErr); }
void ppc_custom_SetZone(void) { mm_set_err(noErr); }
static void return_the_only_zone(void) {
    call_register_trap(t_ZoneStub, 0, 0, 0);
    ppc.r[3] = cpu.a[0];
}
void ppc_custom_GetZone(void) { return_the_only_zone(); }
void ppc_custom_ApplicationZone(void) { return_the_only_zone(); }
void ppc_custom_SystemZone(void) { return_the_only_zone(); }
void ppc_custom_HandleZone(void) { return_the_only_zone(); }
void ppc_custom_PtrZone(void) { return_the_only_zone(); }
void ppc_custom_StackSpace(void) { ppc.r[3] = ppc.r[1] - LAYOUT_HEAP_END; }
void ppc_custom_StripAddress(void) {}
void ppc_custom_SwapMMUMode(void) {
    uint32_t mode = ppc.r[3];
    call_register_trap(t_SwapMMUMode, 0, 0, RD8(mode));
    WR8(mode, (uint8_t)cpu.d[0]);
}
void ppc_custom_PtrToHand(void) {
    uint32_t out = ppc.r[4];
    call_register_trap(t_PtrToHand, 0, ppc.r[3], ppc.r[5]);
    WR32(out, cpu.a[0]);
    ppc.r[3] = os_error_in_d0();
}
void ppc_custom_PtrToXHand(void) {
    cpu.a[1] = ppc.r[4];
    call_register_trap(t_PtrToXHand, 0, ppc.r[3], ppc.r[5]);
    ppc.r[3] = os_error_in_d0();
}
void ppc_custom_PtrAndHand(void) {
    cpu.a[1] = ppc.r[4];
    call_register_trap(t_PtrAndHand, 0, ppc.r[3], ppc.r[5]);
    ppc.r[3] = os_error_in_d0();
}
void ppc_custom_HandAndHand(void) {
    cpu.a[1] = ppc.r[4];
    call_register_trap(t_HandAndHand, 0, ppc.r[3], 0);
    ppc.r[3] = os_error_in_d0();
}

void ppc_custom_Enqueue(void) {
    cpu.a[1] = ppc.r[4];
    call_register_trap(t_Enqueue, 0, ppc.r[3], 0);
}
void ppc_custom_Dequeue(void) {
    cpu.a[1] = ppc.r[4];
    call_register_trap(t_Dequeue, 0, ppc.r[3], 0);
    ppc.r[3] = os_error_in_d0();
}
void ppc_custom_InitQueue(void) {}
void ppc_custom_InitUtil(void) { ppc.r[3] = noErr; }
void ppc_custom_WriteParam(void) { ppc.r[3] = noErr; }
void ppc_custom_AddDrive(void) { call_register_trap(t_AddDrive, 0, ppc.r[5], ppc.r[4] << 16 | (ppc.r[3] & 0xFFFF)); }

static void next_event(uint32_t op) {
    call_register_trap(t_GetOSEvent, op, ppc.r[4], ppc.r[3] & 0xFFFF);
    ppc.r[3] = cpu.d[0] == 0;
}
void ppc_custom_GetOSEvent(void) { next_event(0xA031); }
void ppc_custom_OSEventAvail(void) { next_event(0xA030); }
void ppc_custom_PostEvent(void) {
    call_register_trap(t_PostEvent, 0xA02F, ppc.r[3] & 0xFFFF, ppc.r[4]);
    ppc.r[3] = os_error_in_d0();
}

void ppc_custom_ReadDateTime(void) {
    call_register_trap(t_ReadDateTime, 0, ppc.r[3], 0);
    ppc.r[3] = os_error_in_d0();
}
void ppc_custom_SetDateTime(void) {
    call_register_trap(t_SetDateTime, 0, 0, ppc.r[3]);
    ppc.r[3] = os_error_in_d0();
}
void ppc_custom_SecondsToDate(void) { call_register_trap(t_SecondsToDate, 0, ppc.r[4], ppc.r[3]); }
void ppc_custom_GetTime(void) { call_register_trap(t_SecondsToDate, 0, ppc.r[3], rt_mactime()); }
void ppc_custom_LMGetTicks(void) { ppc.r[3] = RD32(LM_Ticks); }
void ppc_custom_LMGetTime(void) { ppc.r[3] = RD32(LM_Time); }

static int compare_strings(uint32_t a, uint32_t b, int case_sensitive, int diacritic_sensitive) {
    uint32_t op = 0xA050u | (case_sensitive ? 0x0400u : 0) | (diacritic_sensitive ? 0 : 0x0200u);
    cpu.a[1] = b + 1;
    call_register_trap(t_RelString, op, a + 1, (uint32_t)RD8(a) << 16 | RD8(b));
    return (int32_t)cpu.d[0];
}
void ppc_custom_RelString(void) {
    ppc.r[3] = (uint32_t)compare_strings(ppc.r[3], ppc.r[4], (ppc.r[5] & 0xFF) != 0, (ppc.r[6] & 0xFF) != 0);
}
void ppc_custom_EqualString(void) {
    ppc.r[3] = compare_strings(ppc.r[3], ppc.r[4], (ppc.r[5] & 0xFF) != 0, (ppc.r[6] & 0xFF) != 0) == 0;
}

void ppc_custom_SysEnvirons(void) {
    call_register_trap(t_SysEnvirons, 0, ppc.r[4], ppc.r[3]);
    ppc.r[3] = os_error_in_d0();
}
void ppc_custom_SysError(void) { call_register_trap(t_SysError, 0, 0, ppc.r[3]); }
void ppc_custom_CacheFlush(void) { call_register_trap(t_CacheFlush, 0, 0, 0); }
void ppc_custom_FlushInstructionCache(void) {}
void ppc_custom_FlushDataCache(void) {}
void ppc_custom_FlushCodeCache(void) {}

#define TRAP_TABLE_NAMED 0x0200u
#define TOOLBOX_TABLE 0x0400u
static void trap_address(uint32_t table) {
    call_register_trap(t_GetTrapAddress, 0xA046u | table, 0, ppc.r[3]);
    ppc.r[3] = cpu.a[0];
}
void ppc_custom_GetTrapAddress(void) { trap_address(0); }
void ppc_custom_GetOSTrapAddress(void) { trap_address(TRAP_TABLE_NAMED); }
void ppc_custom_GetToolboxTrapAddress(void) { trap_address(TRAP_TABLE_NAMED | TOOLBOX_TABLE); }
void ppc_custom_NGetTrapAddress(void) {
    trap_address(TRAP_TABLE_NAMED | ((ppc.r[4] & 0xFF) ? TOOLBOX_TABLE : 0));
}

enum {
    PB_NAME = 18, PB_VREFNUM = 22, PB_REFNUM = 24, PB_CS_CODE = 26, PB_CS_PARAM = 28, PB_REQCOUNT = 36, PB_ACTCOUNT = 40,
    PB_SIZE = 128, CS_PARAM_SIZE = 22,
};
static uint32_t cleared_param_block(void) {
    static uint32_t pb;
    if (!pb) pb = sys_alloc(PB_SIZE);
    memset(mem + pb, 0, PB_SIZE);
    return pb;
}
void ppc_custom_Allocate(void) {
    uint32_t pb = cleared_param_block(), count = ppc.r[4];
    WR16(pb + PB_REFNUM, (uint16_t)ppc.r[3]);
    WR32(pb + PB_REQCOUNT, RD32(count));
    call_register_trap(t_Allocate, 0, pb, 0);
    WR32(count, RD32(pb + PB_ACTCOUNT));
    ppc.r[3] = os_error_in_d0();
}
#define EXTENDED_LAUNCH 0xA9F2u
void ppc_custom_LaunchApplication(void) {
    call_register_trap(t_Launch, EXTENDED_LAUNCH, ppc.r[3], 0);
    ppc.r[3] = os_error_in_d0();
}
void ppc_custom_Eject(void) {
    uint32_t pb = cleared_param_block();
    WR32(pb + PB_NAME, ppc.r[3]);
    WR16(pb + PB_VREFNUM, (uint16_t)ppc.r[4]);
    call_register_trap(t_Eject, 0, pb, 0);
    ppc.r[3] = os_error_in_d0();
}
static void driver_call(void (*trap)(uint32_t), uint32_t cs_code, uint32_t cs_param) {
    uint32_t pb = cleared_param_block();
    WR16(pb + PB_REFNUM, (uint16_t)ppc.r[3]);
    WR16(pb + PB_CS_CODE, (uint16_t)cs_code);
    if (cs_param) memcpy(mem + pb + PB_CS_PARAM, mem + cs_param, CS_PARAM_SIZE);
    call_register_trap(trap, 0, pb, 0);
    ppc.r[3] = os_error_in_d0();
}
void ppc_custom_Control(void) { driver_call(t_Control, ppc.r[4], ppc.r[5]); }
void ppc_custom_Status(void) {
    uint32_t cs_param = ppc.r[5];
    driver_call(t_Status, ppc.r[4], cs_param);
    if (cs_param) memcpy(mem + cs_param, mem + cpu.a[0] + PB_CS_PARAM, CS_PARAM_SIZE);
}
void ppc_custom_KillIO(void) { driver_call(t_KillIO, 0, 0); }

static uint32_t pascal_to_c_string_in_place(uint32_t s) {
    uint32_t length = s ? RD8(s) : 0;
    if (!s) return 0;
    memmove(mem + s, mem + s + 1, length);
    WR8(s + length, 0);
    return s;
}
static uint32_t c_to_pascal_string_in_place(uint32_t s) {
    if (!s) return 0;
    uint32_t length = 0;
    while (length < 255 && RD8(s + length)) length++;
    memmove(mem + s + 1, mem + s, length);
    WR8(s, (uint8_t)length);
    return s;
}
void ppc_custom_p2cstr(void) { ppc.r[3] = pascal_to_c_string_in_place(ppc.r[3]); }
void ppc_custom_P2CStr(void) { ppc_custom_p2cstr(); }
void ppc_custom_c2pstr(void) { ppc.r[3] = c_to_pascal_string_in_place(ppc.r[3]); }
void ppc_custom_C2PStr(void) { ppc_custom_c2pstr(); }

void ppc_custom_SetA5(void) {
    uint32_t old = RD32(LM_CurrentA5);
    WR32(LM_CurrentA5, ppc.r[3]);
    ppc.r[3] = old;
}

void ppc_custom_DisposeRoutineDescriptor(void) {}

typedef enum {
    PASCAL_STACK_BASED = 0,
    C_STACK_BASED = 1,
    REGISTER_BASED = 2,
    THINK_C_STACK_BASED = 5,
    D0_DISPATCHED_PASCAL = 8,
    D0_DISPATCHED_C = 9,
    D1_DISPATCHED_PASCAL = 12,
    STACK_DISPATCHED_PASCAL = 14,
    SPECIAL_CASE = 15,
} CallingConvention;
typedef enum { NO_BYTES, ONE_BYTE, TWO_BYTES, FOUR_BYTES } SizeCode;
enum {
    RESULT_SIZE_SHIFT = 4, STACK_PARAMETER_SHIFT = 6, STACK_PARAMETER_BITS = 2, MAX_STACK_PARAMETERS = 13,
    RESULT_REGISTER_SHIFT = 6, REGISTER_PARAMETER_SHIFT = 11, REGISTER_PARAMETER_BITS = 5, MAX_REGISTER_PARAMETERS = 4,
    SPECIAL_CASE_PARAMETERS = 8,
};

static CallingConvention convention_of(uint32_t proc_info) { return (CallingConvention)(proc_info & 0xF); }
static SizeCode result_size(uint32_t proc_info) { return (SizeCode)(proc_info >> RESULT_SIZE_SHIFT & 3); }
static SizeCode stack_parameter_size(uint32_t proc_info, int i) {
    return i < MAX_STACK_PARAMETERS ? (SizeCode)(proc_info >> (STACK_PARAMETER_SHIFT + STACK_PARAMETER_BITS * i) & 3) : NO_BYTES;
}
static uint32_t register_parameter(uint32_t proc_info, int i) {
    return i < MAX_REGISTER_PARAMETERS ? proc_info >> (REGISTER_PARAMETER_SHIFT + REGISTER_PARAMETER_BITS * i) & 0x1F : 0;
}

static int universal_parameter_count(uint32_t proc_info) {
    int count = 0;
    switch (convention_of(proc_info)) {
    case PASCAL_STACK_BASED:
    case C_STACK_BASED:
    case THINK_C_STACK_BASED:
    case D0_DISPATCHED_PASCAL:
    case D0_DISPATCHED_C:
    case D1_DISPATCHED_PASCAL:
    case STACK_DISPATCHED_PASCAL:
        while (stack_parameter_size(proc_info, count)) count++;
        return count;
    case REGISTER_BASED:
        while (register_parameter(proc_info, count) & 3) count++;
        return count;
    case SPECIAL_CASE:
        return SPECIAL_CASE_PARAMETERS;
    }
    rt_fatal("CallUniversalProc: unknown calling convention in %08X", proc_info);
    return 0;
}

static void drop_first_arguments(int dropped, int kept) {
    for (int i = 0; i < kept; i++) {
        uint32_t v = ppc_arg(i + dropped);
        if (i < 8) ppc.r[3 + i] = v;
        else WR32(ppc.r[1] + 24 + 4 * (uint32_t)i, v);
    }
}

static uint32_t sized(uint32_t v, SizeCode size) {
    return size == ONE_BYTE ? v & 0xFF : size == TWO_BYTES ? (uint32_t)(int32_t)(int16_t)v : v;
}

static uint32_t *register_68k(uint32_t number) {
    if (number >= 8) rt_fatal("CallUniversalProc: trap register %u is not supported", number);
    return number < 4 ? &cpu.d[number] : &cpu.a[number - 4];
}

static void call_register_based_trap(uint32_t op, uint32_t proc_info) {
    int count = universal_parameter_count(proc_info);
    for (int i = 0; i < count; i++) {
        uint32_t parameter = register_parameter(proc_info, i);
        *register_68k(parameter >> 2) = sized(ppc_arg(i), (SizeCode)(parameter & 3));
    }
    TRAP(op);
    SizeCode size = result_size(proc_info);
    if (size) ppc.r[3] = sized(*register_68k(proc_info >> RESULT_REGISTER_SHIFT & 0x1F), size);
}

static void call_pascal_trap(uint32_t op, uint32_t proc_info) {
    static const char parameter_letters[] = {0, 'B', 'W', 'L'}, result_letters[] = {'V', 'C', 'W', 'L'};
    CallingConvention convention = convention_of(proc_info);
    int count = universal_parameter_count(proc_info), first = 0;
    SelectorPlace place = SELECTOR_NONE;
    uint32_t selector = ppc.r[3];
    if (convention != PASCAL_STACK_BASED) {
        if (convention == D0_DISPATCHED_PASCAL) place = SELECTOR_D0;
        else if (convention == D1_DISPATCHED_PASCAL) cpu.d[1] = selector;
        else place = stack_parameter_size(proc_info, 0) == FOUR_BYTES ? SELECTOR_LONG : SELECTOR_WORD;
        first = 1;
        drop_first_arguments(first, count - first);
    }
    char signature[MAX_STACK_PARAMETERS + 1] = "";
    for (int i = first; i < count; i++) signature[i - first] = parameter_letters[stack_parameter_size(proc_info, i)];
    ppc_bridge_trap(op, signature, result_letters[result_size(proc_info)], place, selector);
}

static void call_universal_trap(uint32_t op, uint32_t proc_info) {
    switch (convention_of(proc_info)) {
    case REGISTER_BASED:
        call_register_based_trap(op, proc_info);
        return;
    case PASCAL_STACK_BASED:
    case D0_DISPATCHED_PASCAL:
    case D1_DISPATCHED_PASCAL:
    case STACK_DISPATCHED_PASCAL:
        call_pascal_trap(op, proc_info);
        return;
    default:
        rt_fatal("CallUniversalProc: trap %04X cannot be called with the convention in %08X", op, proc_info);
    }
}

void ppc_custom_CallUniversalProc(void) {
    uint32_t proc = ppc.r[3], proc_info = ppc.r[4], toc = ppc.r[2], lr = ppc.lr, trap = trap_at_address(proc);
    drop_first_arguments(2, universal_parameter_count(proc_info));
    if (trap) {
        call_universal_trap(trap, proc_info);
    } else {
        ppc.r[12] = proc;
        ppc_call_tvector();
    }
    ppc.r[2] = toc;
    ppc.lr = lr;
}
void ppc_custom_BlockMoveData(void) { ppc_custom_BlockMove(); }

void ppc_custom_OpenRgn(void) { qd_rgn_open(); }
void ppc_custom_CloseRgn(void) { qd_rgn_close(ppc.r[3]); }
void ppc_custom_FrameRoundRect(void) { ppc_bridge(t_FrameRoundRect, "LWW", 'V'); }
void ppc_custom_InvertRgn(void) { ppc_bridge(t_InvertRgn, "L", 'V'); }
void ppc_custom_TextFace(void) {
    uint32_t p = qd_port();
    uint32_t face = ppc.r[3] & 0xFF;
    if (p) WR8(p + PORT_TXFACE, (uint8_t)face);
    qd_pict_text_byte(0x0004, (int)face);
}
void ppc_custom_GetGrayRgn(void) { ppc.r[3] = RD32(LM_GrayRgn); }
void ppc_custom_LMGetGrayRgn(void) { ppc.r[3] = RD32(LM_GrayRgn); }
void ppc_custom_LMSetGrayRgn(void) { WR32(LM_GrayRgn, ppc.r[3]); }
void ppc_custom_LMGetMBarHeight(void) {
    ppc.r[3] = (uint32_t)(int32_t)(int16_t)RD16(LM_MBarHeight);
}
void ppc_custom_LMSetMBarHeight(void) { WR16(LM_MBarHeight, (uint16_t)ppc.r[3]); }
void ppc_custom_HasDepth(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_has_depth(ppc.r[3], (int16_t)ppc.r[4], (int16_t)ppc.r[5],
                                               (int16_t)ppc.r[6]);
}
void ppc_custom_SetDepth(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_set_depth(ppc.r[3], (int16_t)ppc.r[4], (int16_t)ppc.r[5],
                                               (int16_t)ppc.r[6]);
}
void ppc_custom_TestDeviceAttribute(void) {
    ppc.r[3] = qd_test_device_attribute(ppc.r[3], (int16_t)ppc.r[4]) ? 1u : 0u;
}
void ppc_custom_GetNewPalette(void) {
    ppc.r[3] = palette_get_new((int16_t)ppc.r[3]);
}
void ppc_custom_NewPalette(void) {
    ppc.r[3] = palette_new((int16_t)ppc.r[3], ppc.r[4], (int16_t)ppc.r[5], (int16_t)ppc.r[6]);
}
void ppc_custom_DisposePalette(void) { palette_dispose(ppc.r[3]); }
void ppc_custom_GetPalette(void) {
    ppc.r[3] = palette_get(ppc.r[3]);
}
void ppc_custom_SetPalette(void) {
    palette_set(ppc.r[3], ppc.r[4], (int)(ppc.r[5] & 0xFFFF));
}
void ppc_custom_ActivatePalette(void) { palette_activate(ppc.r[3]); }
void ppc_custom_AnimateEntry(void) {
    palette_animate_entry(ppc.r[3], (int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_AnimatePalette(void) {
    palette_animate_palette(ppc.r[3], ppc.r[4], (int16_t)ppc.r[5], (int16_t)ppc.r[6], (int16_t)ppc.r[7]);
}
void ppc_custom_GetEntryColor(void) {
    palette_get_entry_color(ppc.r[3], (int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_SetEntryColor(void) {
    palette_set_entry_color(ppc.r[3], (int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_PmForeColor(void) { palette_pm_color(qd_port(), (int16_t)ppc.r[3], 1); }
void ppc_custom_PmBackColor(void) { palette_pm_color(qd_port(), (int16_t)ppc.r[3], 0); }
void ppc_custom_CloseCPort(void) { ppc_bridge(t_CloseCPort, "L", 'V'); }
void ppc_custom_NewGWorld(void) {
    uint32_t out = ppc.r[3];
    int16_t depth = (int16_t)ppc.r[4];
    uint32_t bounds = ppc.r[5], ctab = ppc.r[6], gdev = ppc.r[7], flags = ppc.r[8];
    ppc.r[3] = (uint32_t)(int32_t)qd_new_gworld(out, depth, bounds, ctab, gdev, flags);
}
void ppc_custom_UpdateGWorld(void) {
    uint32_t out = ppc.r[3];
    int16_t depth = (int16_t)ppc.r[4];
    uint32_t bounds = ppc.r[5], ctab = ppc.r[6], gdev = ppc.r[7], flags = ppc.r[8];
    ppc.r[3] = qd_update_gworld(out, depth, bounds, ctab, gdev, flags);
}
void ppc_custom_DisposeGWorld(void) { qd_dispose_gworld(ppc.r[3]); }
void ppc_custom_GetGWorld(void) {
    uint32_t portp = ppc.r[3], gdhp = ppc.r[4];
    if (portp) WR32(portp, qd_port());
    if (gdhp) WR32(gdhp, qd_current_gdevice());
}
void ppc_custom_SetGWorld(void) {
    uint32_t port = ppc.r[3], gdh = ppc.r[4];
    if (port) qd_set_port(port);
    if (gdh) qd_set_gdevice(gdh);
}
void ppc_custom_GetGWorldDevice(void) { ppc.r[3] = qd_gworld_device(ppc.r[3]); }
void ppc_custom_QDDone(void) { ppc.r[3] = 1; }
void ppc_custom_GetGWorldPixMap(void) { ppc.r[3] = qd_gworld_pixmap(ppc.r[3]); }
void ppc_custom_LockPixels(void) { ppc.r[3] = qd_lock_pixels(ppc.r[3]) ? 1u : 0u; }
void ppc_custom_UnlockPixels(void) { qd_unlock_pixels(ppc.r[3]); }
void ppc_custom_AllowPurgePixels(void) {
    uint32_t pm = ppc.r[3];
    qd_set_pixels_state(pm, (qd_get_pixels_state(pm) & ~0x80u) | 0x40u);
}
void ppc_custom_NoPurgePixels(void) {
    uint32_t pm = ppc.r[3];
    qd_set_pixels_state(pm, qd_get_pixels_state(pm) & ~0x40u);
}
void ppc_custom_GetPixelsState(void) { ppc.r[3] = qd_get_pixels_state(ppc.r[3]); }
void ppc_custom_SetPixelsState(void) { qd_set_pixels_state(ppc.r[3], ppc.r[4]); }
void ppc_custom_GetPixBaseAddr(void) { ppc.r[3] = qd_get_pix_base_addr(ppc.r[3]); }
void ppc_custom_PixMap32Bit(void) { ppc.r[3] = qd_pixmap_32bit(ppc.r[3]) ? 1u : 0u; }
void ppc_custom_NewScreenBuffer(void) {
    uint32_t rect = ppc.r[3];
    int purge = ppc.r[4] != 0;
    uint32_t gdhp = ppc.r[5], pmp = ppc.r[6];
    ppc.r[3] = (uint32_t)(int32_t)qd_new_screen_buffer(rect, purge, gdhp, pmp);
}
void ppc_custom_NewTempScreenBuffer(void) {
    uint32_t rect = ppc.r[3];
    int purge = ppc.r[4] != 0;
    uint32_t gdhp = ppc.r[5], pmp = ppc.r[6];
    ppc.r[3] = (uint32_t)(int32_t)qd_new_screen_buffer(rect, purge, gdhp, pmp);
}
void ppc_custom_DisposeScreenBuffer(void) { qd_dispose_screen_buffer(ppc.r[3]); }
void ppc_custom_GetDblTime(void) { ppc.r[3] = 60; }

void ppc_custom_GetGray(void) {
    ppc.r[3] = qd_get_gray(ppc.r[3], ppc.r[4], ppc.r[5]) ? 1u : 0u;
}
void ppc_custom_CTabChanged(void) { qd_ctab_changed(ppc.r[3]); }
void ppc_custom_PixPatChanged(void) { qd_pixpat_changed(ppc.r[3]); }
void ppc_custom_PortChanged(void) { qd_port_changed(ppc.r[3]); }
void ppc_custom_GDeviceChanged(void) { qd_gdevice_changed(ppc.r[3]); }
void ppc_custom_GetPictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_get_pict_info(ppc.r[3], ppc.r[4], (int16_t)ppc.r[5],
                                                   (int16_t)ppc.r[6], (int16_t)ppc.r[7],
                                                   (int16_t)ppc.r[8]);
}
void ppc_custom_GetPixMapInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_get_pixmap_info(ppc.r[3], ppc.r[4], (int16_t)ppc.r[5],
                                                     (int16_t)ppc.r[6], (int16_t)ppc.r[7],
                                                     (int16_t)ppc.r[8]);
}
void ppc_custom_NewPictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_new_pict_info(ppc.r[3], (int16_t)ppc.r[4],
                                                   (int16_t)ppc.r[5], (int16_t)ppc.r[6],
                                                   (int16_t)ppc.r[7]);
}
void ppc_custom_RecordPictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_record_pict_info(ppc.r[3], ppc.r[4]);
}
void ppc_custom_RecordPixMapInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_record_pixmap_info(ppc.r[3], ppc.r[4]);
}
void ppc_custom_RetrievePictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_retrieve_pict_info(ppc.r[3], ppc.r[4], (int16_t)ppc.r[5]);
}
void ppc_custom_DisposePictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_dispose_pict_info(ppc.r[3]);
}
void ppc_custom_DisposPictInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)qd_dispose_pict_info(ppc.r[3]);
}

void ppc_custom_GetNewCWindow(void) { ppc_bridge(t_GetNewCWindow, "WLL", 'L'); }
void ppc_custom_GetNewWindow(void) { ppc_bridge(t_GetNewWindow, "WLL", 'L'); }
void ppc_custom_NewCWindow(void) { ppc_bridge(t_NewCWindow, "LLLBWLBL", 'L'); }
void ppc_custom_SetDialogItem(void) { ppc_bridge(t_SetDItem, "LWWLL", 'V'); }
void ppc_custom_GetDialogItem(void) { ppc_bridge(t_GetDItem, "LWLLL", 'V'); }
void ppc_custom_GetDialogItemText(void) { ppc_bridge(t_GetIText, "LL", 'V'); }
void ppc_custom_SetDialogItemText(void) { ppc_bridge(t_SetIText, "LL", 'V'); }
void ppc_custom_SelectDialogItemText(void) { ppc_bridge(t_SelIText, "LWWW", 'V'); }
void ppc_custom_SetControlValue(void) { ppc_bridge(t_SetCtlValue, "LW", 'V'); }
void ppc_custom_GetControlValue(void) { ppc_bridge(t_GetCtlValue, "L", 'W'); }
void ppc_custom_SetControlMaximum(void) { ppc_bridge(t_SetCtlMax, "LW", 'V'); }
void ppc_custom_SetControlTitle(void) { ppc_bridge(t_SetCTitle, "LL", 'V'); }
void ppc_custom_FindDialogItem(void) {
    Point p = pt_from_l(ppc.r[4]);
    ppc.r[3] = (uint32_t)(int32_t)dialog_find_item(ppc.r[3], p);
}

void ppc_custom_TEStyleNew(void) { ppc_bridge(t_TENew, "LL", 'L'); }
void ppc_custom_TESetAlignment(void) {
    uint32_t h = ppc.r[4];
    if (h && deref(h)) WR16(deref(h) + 58, (uint16_t)ppc.r[3]);
}
void ppc_custom_TEUseStyleScrap(void) {}
void ppc_custom_TETextBox(void) {
    uint32_t text = ppc.r[3], boxp = ppc.r[5];
    int len = (int32_t)ppc.r[4], just = (int16_t)ppc.r[6];
    if (!boxp) return;
    te_text_box(qd_port(), text, len, rd_rect(boxp), just);
}
void ppc_custom_UprText(void) {
    uint32_t p = ppc.r[3];
    int n = (int32_t)ppc.r[4];
    for (int i = 0; i < n; i++) {
        uint8_t ch = RD8(p + i);
        if (ch >= 'a' && ch <= 'z') WR8(p + i, (uint8_t)(ch - 32));
    }
}

void ppc_custom_NumToString(void) {
    char buf[32];
    snprintf(buf, sizeof buf, "%d", (int32_t)ppc.r[3]);
    c_to_pstr(buf, ppc.r[4]);
}
void ppc_custom_StringToNum(void) {
    char buf[256];
    pstr_to_c(ppc.r[3], buf, sizeof buf);
    WR32(ppc.r[4], (uint32_t)(int32_t)strtol(buf, NULL, 10));
}
void ppc_custom_GetDateTime(void) {
    if (ppc.r[3]) WR32(ppc.r[3], rt_mactime());
}
static void ret_oserr(int err) { ppc.r[3] = (uint32_t)(int32_t)err; }

void ppc_custom_DateToSeconds(void) { WR32(ppc_arg(1), rt_date_to_seconds(ppc_arg(0))); }
void ppc_custom_Date2Secs(void) { ppc_custom_DateToSeconds(); }

void ppc_custom_Microseconds(void) {
    uint64_t now = plat_microseconds();
    WR32(ppc_arg(0), (uint32_t)(now >> 32));
    WR32(ppc_arg(0) + 4, (uint32_t)now);
}

void ppc_custom_NMInstall(void) { ret_oserr(nm_install(ppc_arg(0))); }
void ppc_custom_NMRemove(void) { ret_oserr(nm_remove(ppc_arg(0))); }
void ppc_custom_ReadPartialResource(void) {
    rsrc_read_partial(ppc_arg(0), ppc_arg(1), ppc_arg(2), ppc_arg(3));
}
void ppc_custom_WritePartialResource(void) {
    rsrc_write_partial(ppc_arg(0), ppc_arg(1), ppc_arg(2), ppc_arg(3));
}
void ppc_custom_SetResourceSize(void) { rsrc_set_size(ppc_arg(0), ppc_arg(1)); }
void ppc_custom_SetDialogDefaultItem(void) { ret_oserr(dialog_set_default_item(ppc_arg(0), (int16_t)ppc_arg(1))); }
void ppc_custom_SetDialogCancelItem(void) { ret_oserr(dialog_set_cancel_item(ppc_arg(0), (int16_t)ppc_arg(1))); }
void ppc_custom_StdFilterProc(void) {
    ppc.r[3] = (uint32_t)dialog_standard_filter(ppc_arg(0), ppc_arg(1), ppc_arg(2));
}
void ppc_custom_ShutDwnPower(void) { rt_shut_down(0); }
void ppc_custom_ShutDwnStart(void) { rt_shut_down(1); }
void ppc_custom_Fix2SmallFract(void) { ppc.r[3] = fix_to_small_fract(ppc.r[3]); }
void ppc_custom_SmallFract2Fix(void) { ppc.r[3] &= 0xFFFF; }
enum { TO_LOWER = 0, TO_UPPER = 1, KEEP_CASE = -1 };
static void change_text_case(int to, int strip_marks) { rt_text_case(ppc.r[3], (int16_t)ppc.r[4], to, strip_marks); }
void ppc_custom_LowercaseText(void) { change_text_case(TO_LOWER, 0); }
void ppc_custom_UppercaseText(void) { change_text_case(TO_UPPER, 0); }
void ppc_custom_StripDiacritics(void) { change_text_case(KEEP_CASE, 1); }
void ppc_custom_UppercaseStripDiacritics(void) { change_text_case(TO_UPPER, 1); }
void ppc_custom_UpperString(void) { rt_text_case(ppc_arg(0) + 1, RD8(ppc_arg(0)), 1, !(ppc_arg(1) & 0xFF)); }

void ppc_custom_IUDatePString(void) {
    int32_t dt = (int32_t)ppc.r[3];
    int longFlag = (int16_t)ppc.r[4];
    uint32_t out = ppc.r[5];
    time_t t = (time_t)((int64_t)dt - 2082844800LL);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[128];
    if (longFlag)
        strftime(buf, sizeof buf, "%A, %B %d, %Y", &tmv);
    else
        strftime(buf, sizeof buf, "%m/%d/%y", &tmv);
    c_to_pstr(buf, out);
}
void ppc_custom_GetIndString(void) {
    uint32_t out = ppc.r[3];
    int16_t resID = (int16_t)ppc.r[4];
    int index = (int16_t)ppc.r[5];
    uint32_t len;
    const uint8_t *d = rsrc_raw(FOURCC('S', 'T', 'R', '#'), resID, &len);
    if (!d || len < 2) { WR8(out, 0); return; }
    int count = (d[0] << 8) | d[1];
    int pos = 2;
    for (int i = 1; i <= count && pos < (int)len; i++) {
        int n = d[pos];
        if (i == index) {
            if (pos + 1 + n > (int)len) n = (int)len - pos - 1;
            if (n < 0) n = 0;
            WR8(out, (uint8_t)n);
            for (int k = 0; k < n; k++) WR8(out + 1 + k, d[pos + 1 + k]);
            return;
        }
        pos += 1 + n;
    }
    WR8(out, 0);
}
void ppc_custom_GetString(void) {
    int16_t id = (int16_t)ppc.r[3];
    ppc.r[3] = rsrc_get(FOURCC('S', 'T', 'R', ' '), id);
}
void ppc_custom_GetIndPattern(void) {
    uint32_t out = ppc.r[3];
    int16_t patID = (int16_t)ppc.r[4];
    int index = (int16_t)ppc.r[5];
    uint32_t len;
    const uint8_t *d = rsrc_raw(FOURCC('P', 'A', 'T', '#'), patID, &len);
    memset(mem + out, 0, 8);
    if (!d || len < 2) return;
    int off = 2 + (index - 1) * 8;
    if (off + 8 <= (int)len) memcpy(mem + out, d + off, 8);
}
void ppc_custom_Get1Resource(void) { ppc_bridge(t_GetResource, "LW", 'L'); }
void ppc_custom_GetIntlResource(void) { ppc.r[3] = 0; }
void ppc_custom_GetToolTrapAddress(void) {
    enum { getToolTrapAddress = 0xA746 };
    D(0) = ppc.r[3];
    t_GetTrapAddress(getToolTrapAddress);
    ppc.r[3] = A(0);
}

void ppc_custom_FSMakeFSSpec(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSMakeFSSpec((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_FSpOpenDF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpOpenDF(ppc.r[3], (int)(int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_FSpOpenRF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpOpenRF(ppc.r[3], (int)(int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_FSpCreate(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpCreate(ppc.r[3], ppc.r[4], ppc.r[5], (int)(int16_t)ppc.r[6]);
}
void ppc_custom_FSpDirCreate(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpDirCreate(ppc.r[3], (int)(int16_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_FSpDelete(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpDelete(ppc.r[3]);
}
void ppc_custom_FSpGetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpGetFInfo(ppc.r[3], ppc.r[4]);
}
void ppc_custom_FSpSetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpSetFInfo(ppc.r[3], ppc.r[4]);
}
void ppc_custom_FSpSetFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpSetFLock(ppc.r[3]);
}
void ppc_custom_FSpRstFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpRstFLock(ppc.r[3]);
}
void ppc_custom_FSpRename(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpRename(ppc.r[3], ppc.r[4]);
}
void ppc_custom_FSpCatMove(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpCatMove(ppc.r[3], ppc.r[4]);
}
void ppc_custom_FSpOpenResFile(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpOpenResFile(ppc.r[3], (int)(int16_t)ppc.r[4]);
}
void ppc_custom_FSpCreateResFile(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpCreateResFile(ppc.r[3], ppc.r[4], ppc.r[5], (int)(int16_t)ppc.r[6]);
}
void ppc_custom_FSpExchangeFiles(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSpExchangeFiles(ppc.r[3], ppc.r[4]);
}
void ppc_custom_HOpenDF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HOpenDF((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5],
                                              (int)(int16_t)ppc.r[6], ppc.r[7]);
}
void ppc_custom_HOpenRF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HOpenRF((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5],
                                              (int)(int16_t)ppc.r[6], ppc.r[7]);
}
void ppc_custom_HOpen(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HOpen((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5],
                                           (int)(int16_t)ppc.r[6], ppc.r[7]);
}
void ppc_custom_HCreate(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HCreate((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5],
                                              ppc.r[6], ppc.r[7]);
}
void ppc_custom_DirCreate(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_DirCreate((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_HDelete(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HDelete((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_HGetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HGetFInfo((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_HSetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HSetFInfo((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_HSetFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HSetFLock((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_HRstFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HRstFLock((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5]);
}
void ppc_custom_HRename(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HRename((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_CatMove(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_CatMove((int16_t)ppc.r[3], (int32_t)ppc.r[4], ppc.r[5],
                                              (int32_t)ppc.r[6], ppc.r[7]);
}
void ppc_custom_OpenWD(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_OpenWD((int16_t)ppc.r[3], (int32_t)ppc.r[4], (int32_t)ppc.r[5], ppc.r[6]);
}
void ppc_custom_CloseWD(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_CloseWD((int16_t)ppc.r[3]);
}
void ppc_custom_GetWDInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetWDInfo((int16_t)ppc.r[3], ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_HGetVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HGetVol(ppc.r[3], ppc.r[4], ppc.r[5]);
}
void ppc_custom_HSetVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_HSetVol(ppc.r[3], (int16_t)ppc.r[4], (int32_t)ppc.r[5]);
}
void ppc_custom_GetVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetVol(ppc.r[3], ppc.r[4]);
}
void ppc_custom_GetVInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetVInfo((int16_t)ppc.r[3], ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_SetVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_SetVol(ppc.r[3], (int16_t)ppc.r[4]);
}
void ppc_custom_FlushVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FlushVol(ppc.r[3], (int16_t)ppc.r[4]);
}
void ppc_custom_UnmountVol(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_UnmountVol(ppc.r[3], (int16_t)ppc.r[4]);
}
void ppc_custom_Create(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_Create(ppc.r[3], (int16_t)ppc.r[4], ppc.r[5], ppc.r[6]);
}
void ppc_custom_Open(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_Open((int16_t)ppc.r[4], ppc.r[3], ppc.r[5]);
}
void ppc_custom_OpenRF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_OpenRF((int16_t)ppc.r[4], ppc.r[3], ppc.r[5]);
}
void ppc_custom_FSDelete(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSDelete((int16_t)ppc.r[4], ppc.r[3]);
}
void ppc_custom_Rename(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_Rename((int16_t)ppc.r[4], ppc.r[3], ppc.r[5]);
}
void ppc_custom_GetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetFInfo((int16_t)ppc.r[4], ppc.r[3], ppc.r[5]);
}
void ppc_custom_SetFInfo(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_SetFInfo((int16_t)ppc.r[4], ppc.r[3], ppc.r[5]);
}
void ppc_custom_SetFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_SetFLock((int16_t)ppc.r[4], ppc.r[3]);
}
void ppc_custom_RstFLock(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_RstFLock((int16_t)ppc.r[4], ppc.r[3]);
}
void ppc_custom_FSRead(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSRead((int16_t)ppc.r[3], ppc.r[4], ppc.r[5]);
}
void ppc_custom_FSWrite(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSWrite((int16_t)ppc.r[3], ppc.r[4], ppc.r[5]);
}
void ppc_custom_FSClose(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FSClose((int16_t)ppc.r[3]);
}
void ppc_custom_GetEOF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetEOF((int16_t)ppc.r[3], ppc.r[4]);
}
void ppc_custom_SetEOF(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_SetEOF((int16_t)ppc.r[3], (int32_t)ppc.r[4]);
}
void ppc_custom_GetFPos(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetFPos((int16_t)ppc.r[3], ppc.r[4]);
}
void ppc_custom_SetFPos(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_SetFPos((int16_t)ppc.r[3], (int16_t)ppc.r[4], (int32_t)ppc.r[5]);
}
void ppc_custom_GetVRefNum(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_GetVRefNum((int16_t)ppc.r[3], ppc.r[4]);
}
void ppc_custom_FindFolder(void) {
    ppc.r[3] = (uint32_t)(int32_t)ppc_FindFolder((int16_t)ppc.r[3], ppc.r[4],
                                                (int)ppc.r[5], ppc.r[6], ppc.r[7]);
}
static int file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) { fclose(f); return 1; }
    return 0;
}

int (*rt_headless_open_hook)(char *out, int max);

void ppc_custom_CustomGetFile(void) {
    uint32_t reply = ppc.r[6];
    char out[RT_PATH_MAX] = "";
    int ok = 0;
    if (plat_headless) {
        ok = rt_headless_open_hook ? rt_headless_open_hook(out, sizeof out) : 0;
    } else {
        ok = plat_file_dialog(0, "Open", "", out, sizeof out);
    }
    ppc_fill_std_reply(reply, ok ? out : NULL, 0);
    ppc.r[3] = 0;
}

void ppc_custom_CustomPutFile(void) {
    uint32_t prompt = ppc.r[3], defname = ppc.r[4], reply = ppc.r[5];
    char pr[256] = "", def[256] = "";
    if (prompt) pstr_to_c(prompt, pr, sizeof pr);
    if (defname) pstr_to_c(defname, def, sizeof def);
    if (!def[0]) snprintf(def, sizeof def, "%s", rt_game.default_save);
    char out[RT_PATH_MAX] = "";
    int ok = file_save_dialog(pr, def, out, sizeof out);
    int replacing = ok && file_exists(out);
    ppc_fill_std_reply(reply, ok ? out : NULL, replacing);
    ppc.r[3] = 0;
}

void ppc_custom_PrOpen(void) {}
void ppc_custom_PrClose(void) {}
void ppc_custom_PrCloseDoc(void) {}
void ppc_custom_PrOpenDoc(void) {}
void ppc_custom_PrPicFile(void) {}
void ppc_custom_PrOpenPage(void) {}
void ppc_custom_PrClosePage(void) {}
void ppc_custom_PrValidate(void) { ppc.r[3] = 0; }
void ppc_custom_PrJobDialog(void) { ppc.r[3] = 0; }
void ppc_custom_PrError(void) { ppc.r[3] = 0; }
void ppc_custom_PrintDefault(void) {}
void ppc_custom_PrDefault(void) { print_default_record(ppc.r[3]); }

void ppc_custom_AEInstallEventHandler(void) { ppc.r[3] = 0; }
void ppc_custom_AEProcessAppleEvent(void) { ppc.r[3] = 0; }
void ppc_custom_AEGetNthPtr(void) { ppc.r[3] = (uint32_t)(int32_t)fnfErr; }
void ppc_custom_AEGetParamDesc(void) { ppc.r[3] = (uint32_t)(int32_t)fnfErr; }
void ppc_custom_AECountItems(void) {
    if (ppc.r[4]) WR32(ppc.r[4], 0);
    ppc.r[3] = 0;
}
void ppc_custom_AEDisposeDesc(void) { ppc.r[3] = 0; }

void ppc_custom_SndDoImmediate(void) { ppc_bridge(t_SndDoImmediate, "LL", 'W'); }

void ppc_custom_Delay(void) {
    cpu.a[0] = ppc.r[3];
    t_Delay(0);
}
void ppc_custom_FlushEvents(void) {
    cpu.d[0] = ppc.r[3] & 0xFFFF;
    t_FlushEvents(0);
}
void ppc_custom_SetCurrentA5(void) {}
void ppc_custom_NewRoutineDescriptor(void) {
    ppc.r[3] = ppc.r[3];
}
void ppc_custom_Gestalt(void) {
    uint32_t sel = ppc.r[3], resp = ppc.r[4], value = 0;
    int err = gestalt_query(sel, &value);
    if (resp) WR32(resp, value);
    ppc.r[3] = (uint32_t)(int32_t)err;
}
#endif
