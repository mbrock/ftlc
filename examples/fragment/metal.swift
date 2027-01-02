// MIT License, see LICENSE
// Compare the translated Luv and FTLC passes on the same HDR texture.
import Foundation
import Metal

let device = MTLCreateSystemDefaultDevice()!
let queue = device.makeCommandQueue()!
let w = 256, h = 144
print(device.name, w * h, "pixels")
let vertex = try device.makeLibrary(source: """
    #include <metal_stdlib>
    using namespace metal;
    struct Out { float4 p [[position]]; float2 uv [[user(locn0)]]; };
    vertex Out fullscreen(uint i [[vertex_id]]) {
        float2 uv = float2(i == 1 ? 2 : 0, i == 2 ? 2 : 0);
        return {float4(uv * float2(2, -2) + float2(-1, 1), 0, 1), uv};
    }
    """, options: nil).makeFunction(name: "fullscreen")!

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

func draw(_ path: String) throws -> [SIMD4<Float>] {
    let source = try String(contentsOfFile: path, encoding: .utf8)
    let d = MTLRenderPipelineDescriptor()
    d.vertexFunction = vertex
    d.fragmentFunction = try device.makeLibrary(source: source, options: nil).makeFunction(name: "tonemap_fragment")!
    d.colorAttachments[0].pixelFormat = output.pixelFormat
    let pipeline = try device.makeRenderPipelineState(descriptor: d)
    let pass = MTLRenderPassDescriptor()
    pass.colorAttachments[0].texture = output
    pass.colorAttachments[0].loadAction = .clear
    pass.colorAttachments[0].storeAction = .store
    let cmd = queue.makeCommandBuffer()!
    let enc = cmd.makeRenderCommandEncoder(descriptor: pass)!
    enc.setRenderPipelineState(pipeline)
    enc.setFragmentTexture(input, index: 0)
    enc.setFragmentSamplerState(sampler, index: 0)
    enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
    enc.endEncoding()
    cmd.commit()
    cmd.waitUntilCompleted()
    precondition(cmd.status == .completed, String(describing: cmd.error))
    var pixels = Array(repeating: SIMD4<Float>.zero, count: w * h)
    pixels.withUnsafeMutableBytes { output.getBytes($0.baseAddress!, bytesPerRow: stride, from: region, mipmapLevel: 0) }
    return pixels
}

let luv = try draw("luv.metal"), ftlc = try draw("t.metal"), poster = try draw("print.metal")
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
