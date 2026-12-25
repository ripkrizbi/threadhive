"""Execute the linked multicast archive code and check raw PCB lifetime.

Usage: test_idf61_multicast_archive.py TOOLCHAIN_PREFIX ELF [--expect-defects]

The multicast router and MLD input code exist only as a binary archive. This
interprets the actual Xtensa instructions of the linked ELF, including the
ThreadHive wrappers, and models only what they call outside that code (raw
PCBs, heap, pbufs, locks). Any access to a freed or NULL PCB, or to freed heap,
is an error. --expect-defects is the negative control: an ELF without the
wrappers must show every defect.

It does not model scheduling, timing, radio, DMA or real packet I/O.
"""
import re
import subprocess as sp
import struct
import sys
import tempfile

prefix, elf = sys.argv[1:3]
expect_defects = '--expect-defects' in sys.argv[3:]
M = 0xffffffff


def tool(name, *args):
    return sp.check_output([prefix + name, *args], text=True)


class Defect(Exception):
    pass


symbols, names = {}, {}
for line in tool('nm', elf).splitlines():
    f = line.split()
    if len(f) == 3:
        symbols[f[2]] = int(f[0], 16)
        names.setdefault(int(f[0], 16), []).append(f[2])

INTERPRET = [
    'lwip_hook_ip6_input', 'handle_mldv2_input', 'handle_mld_input$part$0',
    'skip_ipv6_header_and_extensions', 'send_mldv2_report_netif',
    'send_mldv2_joinleave_netif', 'leave_multicast_group_on_backbone_netif',
    'free_all_netif_listener_list', 'free_multicast_listener',
    'lwip_do_multicast_deinit', 'multicast_router_init_on_lwip_task',
    'esp_openthread_multicast_router_init', 'esp_openthread_multicast_router_deinit',
    'esp_openthread_multicast_listener_add', 'esp_openthread_multicast_listener_remove',
    'find_or_create_netif_listener_list', 'esp_openthread_get_lwip_backbone_netif',
    'add_multicast_listener_task', 'esp_openthread_handle_thread_multicast_listener',
    'esp_openthread_probe_backbone_listeners',
]
WRAPPERS = ['__wrap_esp_openthread_get_lwip_backbone_netif', '__wrap_esp_netif_tcpip_exec',
            '__wrap_esp_openthread_multicast_router_init',
            '__wrap_esp_openthread_multicast_router_deinit', 'multicast_lwip_call']
wrapped = WRAPPERS[0] in symbols
if wrapped == expect_defects:
    sys.exit('Wrong ELF for this mode')

# Linked property records can mark code as data; objdump then prints raw words.
temp = tempfile.TemporaryDirectory()
plain = temp.name + '/plain.elf'
tool('objcopy', '-R', '.xt.prop', '-R', '.xt.lit', elf, plain)
code = {}
for name in INTERPRET + (WRAPPERS if wrapped else []):
    if name not in symbols:
        sys.exit('Missing symbol: ' + name)
    for line in tool('objdump', '-d', '--disassemble=' + name, plain).splitlines():
        m = re.match(r'\s*([0-9a-f]+):\t([0-9a-f]+)\s*\t(\S+)\s*(.*)', line)
        if m:
            args = [a.split()[0] for a in re.sub(r'<.*?>|\(.*?\)', '', m[4]).split(',') if a.strip()]
            code[int(m[1], 16)] = (m[3].removesuffix('.n'), args, len(m[2]) // 2)

# Flash contents for literals.
sections = []
for line in tool('objdump', '-h', elf).splitlines():
    f = line.split()
    if len(f) == 7 and f[0].isdigit() and int(f[2], 16) and f[1].startswith('.'):
        if f[1].startswith(('.flash', '.iram', '.dram0.data')):
            sections.append((int(f[3], 16), int(f[2], 16), int(f[5], 16)))
image = open(elf, 'rb').read()

NETIF_FLAGS = 0x20f  # archive reads netif flags at this offset; layout gated by check_idf61.py
BACKBONE, OTHER, THREAD = 0x3f000000, 0x3f001000, 0x3f002000
OT_TASK, LWIP_TASK = 0x51, 0x52


class Machine:
    def __init__(self):
        self.mem, self.dead, self.next, self.sp = {}, {}, 0x3f100000, 0x3f0f0000
        self.pcbs, self.sizes, self.queue, self.sent = set(), {}, [], []
        self.task, self.handler, self.backbone = OT_TASK, 0, BACKBONE
        self.fail_pcb = 0
        for netif in (BACKBONE, OTHER, THREAD):
            self.store(netif + NETIF_FLAGS, 1, 5)  # up and link up

    # Memory
    def check(self, address):
        if address < 0x1000:
            raise Defect('NULL dereference')
        if address in self.dead:
            raise Defect('use after free: ' + self.dead[address])

    def load(self, address, size):
        value = 0
        for i in range(size):
            a = address + i
            self.check(a)
            byte = self.mem.get(a)
            if byte is None:
                byte = 0
                for base, length, offset in sections:
                    if base <= a < base + length:
                        byte = image[offset + a - base]
            value |= byte << 8 * i
        return value

    def store(self, address, size, value):
        for i in range(size):
            self.check(address + i)
            self.mem[address + i] = value >> 8 * i & 255

    def alloc(self, size, fill=0xa5):
        a = self.next
        self.next += (size + 31) & ~15  # never reused, so stale pointers stay visible
        self.sizes[a] = size
        for i in range(size):
            self.mem[a + i] = fill
        return a

    def free(self, a, what='heap'):
        if a == 0:
            return
        if a not in self.sizes or a in self.dead:
            raise Defect('invalid or double free: ' + what)
        for i in range(self.sizes[a]):
            self.dead[a + i] = what

    # External functions. Return value goes to the caller's a10.
    def external(self, address, a):
        for name in names.get(address, []):
            f = getattr(self, 'x_' + name.removeprefix('__real_'), None)
            if f:
                return (f(*a[:f.__code__.co_argcount - 1]) or 0) & M
        if address == 0x4000c44c:  # ROM memset if linked by address only
            return self.x_memset(*a[:3])
        raise SystemExit(f'Unmodelled call {address:#x} {names.get(address)}')

    def x_malloc(self, n): return self.alloc(n)
    def x_calloc(self, n, m): return self.alloc(n * m, 0)
    def x_free(self, p): self.free(p)

    def x_memset(self, p, v, n):
        for i in range(n):
            self.store(p + i, 1, v & 255)
        return p

    def x_memcpy(self, d, s, n):
        for i in range(n):
            self.store(d + i, 1, self.load(s + i, 1))
        return d

    def x_memcmp(self, p, q, n):
        for i in range(n):
            d = self.load(p + i, 1) - self.load(q + i, 1)
            if d:
                return d
        return 0

    def x_esp_log(self, *a): pass
    def x_esp_log_timestamp(self): return 0
    def x_ip6addr_ntoa(self, a): return 0x3f0ff000
    def x_to_underlying_lwip_netif(self, n): return n
    def x_esp_openthread_get_netif(self): return THREAD
    def x_esp_openthread_get_backbone_netif(self): return self.backbone
    def x_esp_openthread_get_instance(self): return 0x3f0fe000
    def x_esp_netif_get_handle_from_ifkey(self, k): return THREAD
    def x_xTaskGetCurrentTaskHandle(self): return self.task
    def x_esp_openthread_task_switching_lock_release(self): assert self.task == OT_TASK
    def x_esp_openthread_task_switching_lock_acquire(self, t):
        assert self.task == OT_TASK
        return 1
    def x_otBackboneRouterSetMulticastListenerCallback(self, i, handler, ctx): self.handler = handler
    def x_otBackboneRouterGetState(self, i): return 2  # Primary
    def x_esp_openthread_multicast_forwarding_set_enabled(self, on): assert self.task == OT_TASK
    def x_esp_openthread_multicast_forward_packet(self, p, n): pass

    def x_tcpip_callback(self, fn, ctx):
        self.queue.append((fn, ctx))

    def x_esp_netif_tcpip_exec(self, fn, ctx):
        self.drain()
        self.task = LWIP_TASK
        result = self.call(fn, ctx)
        self.task = OT_TASK
        self.after_exec()
        return result

    def after_exec(self): pass

    def drain(self):
        while self.queue:
            fn, ctx = self.queue.pop(0)
            self.lwip(fn, ctx)

    def lwip(self, fn, *a):
        old, self.task = self.task, LWIP_TASK
        result = self.call(fn, *a)
        self.task = old
        return result

    def pcb(self, p, use):
        if p not in self.pcbs:
            raise Defect(f'{use} on {"NULL" if not p else "freed"} PCB')

    def x_raw_new_ip_type(self, t, proto):
        assert self.task == LWIP_TASK
        if self.fail_pcb and proto == self.fail_pcb:
            return 0
        p = self.alloc(80, 0)
        self.pcbs.add(p)
        return p

    def x_raw_remove(self, p):
        self.pcb(p, 'raw_remove')
        self.pcbs.remove(p)
        self.free(p, 'raw PCB')

    def x_raw_bind_netif(self, p, n):
        self.pcb(p, 'raw_bind_netif')
        assert n, 'NULL backbone reached a send path'

    def x_raw_sendto(self, p, buf, dst):
        self.pcb(p, 'raw_sendto')
        self.sent.append(self.load(self.load(buf + 4, 4), 1))

    def x_mld6_joingroup_netif(self, n, addr): assert n == self.backbone

    def x_pbuf_alloc(self, layer, n, kind):
        p, data = self.alloc(24, 0), self.alloc(n)
        self.store(p + 4, 4, data)
        self.store(p + 8, 2, n)
        self.store(p + 10, 2, n)
        return p

    def x_pbuf_free(self, p):
        self.free(self.load(p + 4, 4))
        self.free(p)

    # Interpreter: windowed ABI modelled as a fresh frame per call.
    def call(self, target, *args, depth=0):
        if target not in code:
            return self.external(target, [*args, *[0] * 8])
        assert depth < 40
        r = [0] * 16
        r[1] = self.sp - 0x400 * depth
        r[2:2 + len(args)] = [x & M for x in args]
        pc = target
        for _ in range(20000):
            op, a, size = code[pc]
            nxt = pc + size

            def R(i): return r[int(a[i][1:])]
            def I(i): return int(a[i], 0)
            def W(v): r[int(a[0][1:])] = v & M
            def S(v): return v - (1 << 32) if v >> 31 else v
            def T(i): return int(a[i], 16)
            jump = None
            if op == 'entry': r[1] = (r[1] - I(1)) & M
            elif op == 'retw': return r[2]
            elif op in ('call8', 'callx8'):
                target2 = T(0) if op == 'call8' else R(0)
                r[10] = self.call(target2, *r[10:16], depth=depth + 1) & M
                r[8] = r[9] = r[11] = r[12] = r[13] = r[14] = r[15] = 0xdeadbeef  # caller-saved
            elif op == 'l32r': W(self.load(T(1), 4))
            elif op == 'mov': W(R(1))
            elif op == 'movi': W(I(1))
            elif op == 'l32i': W(self.load(R(1) + I(2) & M, 4))
            elif op == 'l16ui': W(self.load(R(1) + I(2) & M, 2))
            elif op == 'l8ui': W(self.load(R(1) + I(2) & M, 1))
            elif op == 's32i': self.store(R(1) + I(2) & M, 4, R(0))
            elif op == 's16i': self.store(R(1) + I(2) & M, 2, R(0))
            elif op == 's8i': self.store(R(1) + I(2) & M, 1, R(0))
            elif op in ('addi', 'addmi'): W(R(1) + I(2))
            elif op == 'add': W(R(1) + R(2))
            elif op == 'addx4': W(R(1) * 4 + R(2))
            elif op == 'addx2': W(R(1) * 2 + R(2))
            elif op == 'sub': W(R(1) - R(2))
            elif op == 'neg': W(-R(1))
            elif op == 'or': W(R(1) | R(2))
            elif op == 'and': W(R(1) & R(2))
            elif op == 'xor': W(R(1) ^ R(2))
            elif op == 'slli': W(R(1) << I(2))
            elif op == 'srli': W(R(1) >> I(2))
            elif op == 'extui': W(R(1) >> I(2) & (1 << I(3)) - 1)
            elif op == 'sext':
                bits = I(2) + 1
                v = R(1) & (1 << bits) - 1
                W(v - (1 << bits) if v >> bits - 1 else v)
            elif op == 'moveqz': W(R(1)) if R(2) == 0 else None
            elif op == 'movnez': W(R(1)) if R(2) != 0 else None
            elif op in ('memw', 'nop'): pass
            elif op == 'j': jump = T(0)
            elif op == 'beqz': jump = T(1) if R(0) == 0 else None
            elif op == 'bnez': jump = T(1) if R(0) != 0 else None
            elif op == 'beq': jump = T(2) if R(0) == R(1) else None
            elif op == 'bne': jump = T(2) if R(0) != R(1) else None
            elif op == 'beqi': jump = T(2) if S(R(0)) == I(1) else None
            elif op == 'bnei': jump = T(2) if S(R(0)) != I(1) else None
            elif op == 'bltu': jump = T(2) if R(0) < R(1) else None
            elif op == 'bgeu': jump = T(2) if R(0) >= R(1) else None
            elif op == 'bltui': jump = T(2) if R(0) < I(1) else None
            elif op == 'bgeui': jump = T(2) if R(0) >= I(1) else None
            elif op == 'bany': jump = T(2) if R(0) & R(1) else None
            elif op == 'bnone': jump = T(2) if not R(0) & R(1) else None
            elif op == 'ball': jump = T(2) if R(0) & R(1) == R(1) else None
            elif op == 'bnall': jump = T(2) if R(0) & R(1) != R(1) else None
            elif op == 'bbci': jump = T(2) if not R(0) >> I(1) & 1 else None
            elif op == 'bbsi': jump = T(2) if R(0) >> I(1) & 1 else None
            else: raise SystemExit(f'Unmodelled instruction {pc:#x} {op} {a}')
            pc = nxt if jump is None else jump
        raise SystemExit('Instruction limit')

    # Scenario steps
    def bss(self, name): return self.load(symbols[name], 4)
    def attach(self, netif):
        self.backbone = netif
        self.store(symbols['_ZL7s_netif'], 4, netif)
    def start(self):
        return self.call(symbols[('__wrap_' if wrapped else '') + 'esp_openthread_multicast_router_init'])
    def stop(self):
        self.handler = 0  # the adapter detaches this callback first
        self.call(symbols[('__wrap_' if wrapped else '') + 'esp_openthread_multicast_router_deinit'])

    def input(self, icmp, netif=None):
        dst = bytes.fromhex('ff02' + '00' * 13 + '16')
        packet = struct.pack('>IHBB', 6 << 28, len(icmp), 58, 1) + bytes.fromhex('fe80' + '00' * 13 + '01') + dst + icmp
        buf = self.alloc(24, 0)
        data = self.alloc(len(packet))
        for i, b in enumerate(packet):
            self.store(data + i, 1, b)
        self.store(buf + 4, 4, data)
        self.store(buf + 8, 2, len(packet))
        self.store(buf + 10, 2, len(packet))
        self.lwip(symbols['lwip_hook_ip6_input'], buf, netif or self.backbone)

    def join(self): self.input(struct.pack('>BBHHH', 143, 0, 0, 0, 1) + bytes([4, 0, 0, 0]) + GROUP)
    def join_v1(self): self.input(struct.pack('>BBHHH', 131, 0, 0, 0, 0) + GROUP)
    def query(self): self.input(struct.pack('>BBHHH', 130, 0, 0, 1000, 0) + bytes(20))
    def thread_join(self):
        address = self.alloc(16)
        for i, b in enumerate(GROUP):
            self.store(address + i, 1, b)
        assert self.handler
        self.call(self.handler, 0, 0, address)
        self.drain()
    def probe(self): return self.lwip(symbols['esp_openthread_probe_backbone_listeners'])


GROUP = bytes.fromhex('ff05' + '00' * 13 + '02')  # the group seen on the bench


def p1_after_suspend(m, join='join'):
    m.attach(BACKBONE); assert m.start() == 0; m.stop()
    getattr(m, join)(); m.query()


def p1_first_bind(m):
    m.attach(BACKBONE); m.join(); m.query()


def p1_after_failed_init(m):
    m.attach(BACKBONE); assert m.start() == 0; m.stop()
    m.fail_pcb = 58
    assert m.start() != 0
    m.fail_pcb = 0
    m.join(); m.query()


def p1_failed_first_init(m):
    m.attach(BACKBONE); m.fail_pcb = 17
    assert m.start() != 0
    m.join(); m.query()


def p1_between_callbacks(m):
    # Input directly after the deinit callback, before the OT task resumes.
    m.attach(BACKBONE); assert m.start() == 0
    m.after_exec = lambda: (m.join(), m.query())
    m.stop()


def p2_up(m, new=OTHER):
    m.attach(BACKBONE); assert m.start() == 0
    m.thread_join(); m.stop()


def p2_failed_reinit(m):
    m.attach(BACKBONE); assert m.start() == 0
    m.thread_join(); m.stop(); m.attach(OTHER); m.fail_pcb = 58
    assert m.start() != 0


def normal(m):
    m.attach(BACKBONE)
    for cycle in range(30):
        m.attach(OTHER if cycle % 3 == 2 else BACKBONE)
        assert m.start() == 0
        assert len(m.pcbs) == 2 and m.handler
        before = len(m.sent)
        m.join(); m.join_v1(); m.thread_join(); m.query()
        # The Thread listener's join and the query's report must still be sent.
        assert m.sent[before:] == [143, 143], m.sent[before:]
        assert m.probe() == 0 and m.sent[-1] == 130
        if cycle % 2:
            m.store(m.backbone + NETIF_FLAGS, 1, 0)  # plain unplug
        m.stop()
        assert not m.pcbs and not m.bss('s_netif_listener_lists')
        m.store(m.backbone + NETIF_FLAGS, 1, 5)
        if wrapped:
            m.join(); m.query()
            assert not m.bss('s_netif_listener_lists'), 'listener kept without PCBs'


def quiet(m):  # safe with and without the fix
    m.attach(BACKBONE); assert m.start() == 0; m.stop(); m.query()
    assert m.start() == 0
    m.thread_join()
    m.store(BACKBONE + NETIF_FLAGS, 1, 0)
    m.stop()


defects = {
    'P1 MLDv2 join and query after suspension': p1_after_suspend,
    'P1 MLDv1 join and query after suspension': lambda m: p1_after_suspend(m, 'join_v1'),
    'P1 input immediately after the teardown callback': p1_between_callbacks,
    'P1 input before the first bind': p1_first_bind,
    'P1 input after a failed rebind': p1_after_failed_init,
    'P1 input after a failed first bind': p1_failed_first_init,
    'P2 Thread listener, backbone still up': p2_up,
}
controls = {'query without listeners; teardown after link loss': quiet}
if wrapped:
    controls.update({'P2 Thread listener, then a failed rebind': p2_failed_reinit,
                     '30 bind/suspend cycles, joins, reports and probes': normal})
for name, scenario in defects.items():
    try:
        scenario(Machine())
    except Defect as e:
        if not expect_defects:
            sys.exit(f'FAIL {name}: {e}')
        print(f'PASS negative control reproduces {name}: {e}')
    else:
        if expect_defects:
            sys.exit(f'FAIL defect not reproduced: {name}')
        print('PASS', name)
for name, scenario in controls.items():
    scenario(Machine())
    print('PASS', name)
