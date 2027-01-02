// MIT License, see LICENSE
// Compare the translated Luv and FTLC passes on the same HDR texture.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let w = 256, h = 144
print(device.name, w * h, "pixels")

func texture(_ usage: MTLTextureUsage) -> MTLTexture {
    let d = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .rgba32Float, width: w, height: h, mipmapped: false)
    d.usage = usage
    d.storageMode = .shared
    return device.makeTexture(descriptor: d)!
}
let input = texture(.shaderRead), output = texture(.renderTarget)
let region = MTLRegionMake2D(0, 0, w, h)
let stride = w * MemoryLayout<SIMD4<Float>>.stride
let sampler = device.makeSamplerState(descriptor: MTLSamplerDescriptor())!
var pattern = [SIMD4<Float>]()
for y in 0..<h {
    for x in 0..<w {
        pattern.append(SIMD4(Float(x) / 64, Float(y) / 128, Float((3*x + y) % 251) / 64, 1))
    }
}
pattern.withUnsafeBytes { input.replace(region: region, mipmapLevel: 0, withBytes: $0.baseAddress!, bytesPerRow: stride) }

func draw(_ name: String, entry: String = "tonemap", vertices: [Float]? = nil) throws -> [SIMD4<Float>] {
    func stage(_ kind: String) throws -> MTLFunction {
        let source = try String(contentsOfFile: "\(name).\(kind).metal", encoding: .utf8)
        return try device.makeLibrary(source: source, options: nil).makeFunction(name: "\(entry)_\(kind)")!
    }
    let d = MTLRenderPipelineDescriptor()
    d.vertexFunction = try stage("vertex")
    d.fragmentFunction = try stage("fragment")
    if vertices != nil {
        let layout = MTLVertexDescriptor()
        for (i, format) in [MTLVertexFormat.float2, .float3, .float4].enumerated() {
            layout.attributes[i].format = format
            layout.attributes[i].offset = [0, 8, 20][i]
        }
        layout.layouts[0].stride = 36
        d.vertexDescriptor = layout
    }
    d.colorAttachments[0].pixelFormat = output.pixelFormat
    let pipeline = try device.makeRenderPipelineState(descriptor: d)
    let pass = MTLRenderPassDescriptor()
    pass.colorAttachments[0].texture = output
    pass.colorAttachments[0].loadAction = .clear
    pass.colorAttachments[0].storeAction = .store
    let cmd = queue.makeCommandBuffer()!
    let enc = cmd.makeRenderCommandEncoder(descriptor: pass)!
    enc.setRenderPipelineState(pipeline)
    if let vertices {
        vertices.withUnsafeBytes { enc.setVertexBytes($0.baseAddress!, length: $0.count, index: 0) }
    } else {
        enc.setFragmentTexture(input, index: 0)
        enc.setFragmentSamplerState(sampler, index: 0)
    }
    enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
    enc.endEncoding()
    cmd.commit()
    cmd.waitUntilCompleted()
    precondition(cmd.status == .completed, String(describing: cmd.error))
    var pixels = Array(repeating: SIMD4<Float>.zero, count: w * h)
    pixels.withUnsafeMutableBytes { output.getBytes($0.baseAddress!, bytesPerRow: stride, from: region, mipmapLevel: 0) }
    return pixels
}

let luv = try draw("luv"), ftlc = try draw("tonemap"), poster = try draw("print")
var delta: Float = 0, error: Float = 0, changed = 0
for i in pattern.indices {
    precondition(ftlc[i].w == 1 && luv[i].w == 1 && poster[i].w == 1)
    for j in 0..<3 {
        let x = pattern[i][j] * 0.8
        let y = x * (x * 2.51 + 0.03) / (x * (x * 2.43 + 0.59) + 0.14)
        let expected = pow(min(1, y), 0.4545454)
        precondition(ftlc[i][j].isFinite && luv[i][j].isFinite && poster[i][j].isFinite)
        delta = max(delta, abs(ftlc[i][j] - luv[i][j]))
        error = max(error, abs(ftlc[i][j] - expected))
        if abs(poster[i][j] - ftlc[i][j]) > 0.05 { changed += 1 }
    }
}
print("max vs Luv", delta, "max vs CPU", error, "changed channels", changed)
precondition(delta < 0.001 && error < 0.001 && changed > w * h)

// Position, normal, color. After interpolation red and green are the
// pixel center in normalized coordinates. The tangent is (0.8, -0.6, 0).
let mesh = try draw("attributes", entry: "mesh", vertices: [
    -1, -1,  3, 4, 0,  0, 0, 0.25, 0.75,
     3, -1,  3, 4, 0,  2, 0, 0.25, 0.75,
    -1,  3,  3, 4, 0,  0, 2, 0.25, 0.75,
])
var meshError: Float = 0
for i in mesh.indices {
    let u = (Float(i % w) + 0.5) / Float(w), v = (Float(i / w) + 0.5) / Float(h)
    let expected = SIMD4<Float>(1.175, 1.75 * u - 0.6, 1.875 * v, 0.75)
    for j in 0..<4 {
        precondition(mesh[i][j].isFinite)
        meshError = max(meshError, abs(mesh[i][j] - expected[j]))
    }
}
print("max attribute error", meshError)
precondition(meshError < 0.001)
