// MIT License, see LICENSE
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
print(device.name)
let queue = device.makeCommandQueue()!
let count = 4099, lanes = 4160
for argument in CommandLine.arguments.dropFirst() {
    let parts = argument.split(separator: ":")
    let path = String(parts[0]), fade = Float(parts[1])!
    let lib = try device.makeLibrary(URL: URL(fileURLWithPath: path))
    let pipeline = try device.makeComputePipelineState(function: lib.makeFunction(name: "main0")!)
    let b = device.makeBuffer(length: 256 + lanes * 16, options: .storageModeShared)!
    let p = b.contents()
    var address = b.gpuAddress
    p.storeBytes(of: UInt32(count), as: UInt32.self)
    p.storeBytes(of: address + 96, toByteOffset: 8, as: UInt64.self)
    p.storeBytes(of: Float(0.5), toByteOffset: 16, as: Float.self)
    p.storeBytes(of: address + 256, toByteOffset: 96, as: UInt64.self)
    p.storeBytes(of: Float(0.25), toByteOffset: 104, as: Float.self)
    let samples = p.advanced(by: 256).bindMemory(to: SIMD4<Float>.self, capacity: lanes)
    var reference = (0..<lanes).map { i in
        SIMD4<Float>(Float(i % 301) / 17 - 3, Float(i % 47) / 46, -7, -0.125)
    }
    reference[0] = SIMD4<Float>(1.75, 1, -7, 0)
    for i in 0..<lanes { samples[i] = reference[i] }
    let cmd = queue.makeCommandBuffer()!
    let enc = cmd.makeComputeCommandEncoder()!
    enc.setComputePipelineState(pipeline)
    enc.setBytes(&address, length: 8, index: 0)
    enc.useResource(b, usage: [.read, .write])
    enc.dispatchThreadgroups(MTLSize(width: lanes / 64, height: 1, depth: 1),
                             threadsPerThreadgroup: MTLSize(width: 64, height: 1, depth: 1))
    enc.endEncoding()
    cmd.commit()
    cmd.waitUntilCompleted()
    guard cmd.status == .completed else { fatalError(String(describing: cmd.error)) }
    var error: Float = 0
    for i in 0..<lanes {
        var v = reference[i]
        if i < count {
            let t = max(0, min(1, (v.x + 0.25) / fade))
            v.z = v.y * v.y * t * t * (3 - 2 * t)
            v.w += (v.z - v.w) * 0.5
        }
        let result = samples[i]
        precondition(result.x == v.x && result.y == v.y && result.z.isFinite && result.w.isFinite)
        if i >= count { precondition(result == v) }
        error = max(error, abs(result.z - v.z), abs(result.w - v.w))
    }
    print(path, samples[0], count, "samples, max absolute error", error, lanes - count, "guards intact")
    precondition(error < 1e-6)
}
