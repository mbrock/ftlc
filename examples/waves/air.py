"""Translate just live_gpu.cpp's validated compute dialect to Xcode 27.3 AIR.

One constant buffer holds one device address. Preserve explicit member offsets
and pointer strides, including host padding, rather than inferring a new layout.
"""
import struct, subprocess, sys

ops = {'FAdd':'fadd', 'FSub':'fsub', 'FMul':'fmul', 'FDiv':'fdiv',
       'IAdd':'add', 'ISub':'sub', 'IMul':'mul', 'UDiv':'udiv',
       'ULessThan':'icmp ult', 'UGreaterThan':'icmp ugt',
       'FOrdLessThan':'fcmp olt', 'FOrdGreaterThan':'fcmp ogt'}
device = 'i8 addrspace(1)*'
types, pointee, offsets, strides, ty, values = {}, {}, {}, {}, {}, {}
def name(i): return values.get(i, '%v' + i[1:])
def label(i): return '%b' + i[1:]
def emit(text): print('  ' + text)

print('target triple = "air64_v29-apple-macosx27.3.0"')
text = subprocess.check_output(['spirv-dis', '--raw-id', '--no-header', sys.argv[1]], text=True)
for line in text.splitlines():
    parts = line.split()
    if not parts: continue
    result = None
    if parts[0].startswith('%'):
        result, _, *parts = parts
    op, *args = parts
    op = op.removeprefix('Op')
    if op in ('Capability','MemoryModel','EntryPoint','ExecutionMode','SelectionMerge','TypeVoid','TypeFunction','TypeStruct'):
        continue
    if op == 'MemberDecorate':
        rec, member, kind, offset = args
        assert kind == 'Offset'
        offsets[rec, member] = int(offset)
    elif op == 'Decorate':
        if args[1] == 'ArrayStride': strides[args[0]] = int(args[2])
    elif op == 'TypePointer':
        pointee[result] = args[1]
        types[result] = device
    elif op in ('TypeFloat','TypeInt','TypeBool','TypeVector'):
        types[result] = {'TypeFloat':'float','TypeInt':'i32','TypeBool':'i1','TypeVector':'<3 x i32>'}[op]
    elif op == 'Variable':
        ty[result] = args[0]
        values[result] = {'PushConstant':'%arg','Input':'%gid'}[args[1]]
    elif op == 'Function': print('define void @main0(i64 addrspace(2)* %arg, <3 x i32> %gid) {')
    elif op == 'Label': print(label(result)[1:] + ':')
    elif op == 'Branch': emit('br label ' + label(args[0]))
    elif op == 'BranchConditional': emit(f'br i1 {name(args[0])}, label {label(args[1])}, label {label(args[2])}')
    elif op == 'Return': emit('ret void')
    elif op == 'FunctionEnd': print('}')
    elif op == 'Store':
        ptr, val, mode, align = args
        assert mode == 'Aligned'
        t = types[ty[val]]
        temp = '%store' + ptr[1:]
        emit(f'{temp} = bitcast {device} {name(ptr)} to {t} addrspace(1)*')
        emit(f'store {t} {name(val)}, {t} addrspace(1)* {temp}, align {align}')
    else:
        ty[result], *a = args
        t, dst = types[ty[result]], name(result)
        x = name(a[0])
        if op == 'Constant':
            if t == 'float':
                f = struct.unpack('f', struct.pack('f', float(a[0])))[0]
                values[result] = '0x' + struct.pack('>d', f).hex()
            else: values[result] = a[0]
        elif op == 'Load' and x == '%gid': values[result] = x
        elif op == 'CompositeExtract': emit(f'{dst} = extractelement <3 x i32> {x}, i32 {a[1]}')
        elif op == 'AccessChain':
            off = offsets[pointee[ty[a[0]]], name(a[1])]
            if off == 0: values[result] = x
            else: emit(f'{dst} = getelementptr i8, {device} {x}, i64 {off}')
        elif op == 'PtrAccessChain':
            emit(f'{dst}i = zext i32 {name(a[1])} to i64')
            emit(f'{dst}off = mul i64 {dst}i, {strides[ty[result]]}')
            emit(f'{dst} = getelementptr i8, {device} {x}, i64 {dst}off')
        elif op == 'Load' and x == '%arg':
            emit(f'{dst}a = load i64, i64 addrspace(2)* %arg, align 8')
            emit(f'{dst} = inttoptr i64 {dst}a to {device}')
        elif op == 'Load':
            assert a[1] == 'Aligned'
            emit(f'{dst}p = bitcast {device} {x} to {t} addrspace(1)*')
            emit(f'{dst} = load {t}, {t} addrspace(1)* {dst}p, align {a[2]}')
        elif op == 'Phi': emit(f'{dst} = phi {t} [{x}, {label(a[1])}], [{name(a[2])}, {label(a[3])}]')
        elif op == 'FNegate': emit(f'{dst} = fneg float {x}')
        elif op in ops: emit(f'{dst} = {ops[op]} {types[ty[a[0]]]} {x}, {name(a[1])}')
        else: raise ValueError(line)

print('''!air.version = !{!0}
!air.language_version = !{!1}
!air.kernel = !{!2}
!0 = !{i32 2, i32 9, i32 0}
!1 = !{!"Metal", i32 3, i32 0, i32 0}
!2 = !{void (i64 addrspace(2)*, <3 x i32>)* @main0, !3, !4}
!3 = !{}
!4 = !{!5, !6}
!5 = !{i32 0, !"air.buffer", !"air.buffer_size", i32 8, !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"ulong", !"air.arg_name", !"root"}
!6 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint3", !"air.arg_name", !"gid"}''')
