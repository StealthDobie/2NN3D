// Opt-in host for the C web_instances API. Acquire a WebGPU canvas only after
// the adapter, device and all pipelines are ready so WebGL 2 remains available.
export async function attachInstanceDevice(module, canvas, {webgpu = false} = {}) {
    if (module.instanceDevice) throw Error('Instance device already attached');
    let host;
    let fallback;
    if (webgpu) {
        try {
            host = await createGPU(canvas);
        } catch (err) {
            fallback = err.message;
        }
    }
    if (!host) {
        const gl = canvas.getContext('webgl2', {
            antialias:false, alpha:false, depth:true, stencil:false
        });
        if (!gl) throw Error('WebGL 2 unavailable');
        const context = module.GL.registerContext(gl, {majorVersion:2, enableExtensionsByDefault:false});
        if (!context || !module.GL.makeContextCurrent(context)) throw Error('WebGL 2 registration');
        host = {
            backend:'webgl2', fallback,
            mode() {
                if (gl.isContextLost() || !canvas.width || !canvas.height) return 0;
                if (gl.drawingBufferWidth !== canvas.width || gl.drawingBufferHeight !== canvas.height)
                    return 0;
                gl.viewport(0, 0, canvas.width, canvas.height);
                return 1;
            },
            close() { module.GL.deleteContext(context); }
        };
    }
    module.instanceDevice = host;
    return {
        backend:host.backend, fallback,
        close() {
            if (module.instanceDevice === host) {
                host.close();
                delete module.instanceDevice;
            }
        }
    };
}

async function createGPU(canvas) {
    const adapter = await navigator.gpu?.requestAdapter();
    if (!adapter) throw Error('WebGPU adapter unavailable');
    const device = await adapter.requestDevice();
    try {
        const response = await fetch(new URL('web_instances.wgsl', import.meta.url));
        if (!response.ok) throw Error('Instance shader unavailable');
        const module = device.createShaderModule({code:await response.text()});
        const format = navigator.gpu.getPreferredCanvasFormat();
        const render = await device.createRenderPipelineAsync({
            layout:'auto',
            vertex:{module, entryPoint:'vertex', buffers:[{arrayStride:48, attributes:[
                {shaderLocation:0, offset:0, format:'float32x3'},
                {shaderLocation:1, offset:12, format:'float32x3'}]}]},
            fragment:{module, entryPoint:'fragment', targets:[{format}]},
            primitive:{topology:'triangle-list', frontFace:'cw', cullMode:'back'},
            depthStencil:{format:'depth24plus', depthWriteEnabled:true, depthCompare:'less-equal'}
        });
        const present = await device.createRenderPipelineAsync({
            layout:'auto',
            vertex:{module, entryPoint:'screen'},
            fragment:{module, entryPoint:'present', targets:[{format}]}
        });
        const context = canvas.getContext('webgpu');
        if (!context) throw Error('WebGPU canvas unavailable');
        context.configure({device, format, alphaMode:'opaque'});
        return gpuHost(context, device, render, present, format);
    } catch (err) {
        device.destroy();
        throw err;
    }
}

function gpuHost(context, device, render, present, format) {
    const usage = GPUBufferUsage;
    const batches = new Map();
    let depth, color, source, failed = false;
    device.lost.then(() => { failed = true; });
    device.addEventListener('uncapturederror', event => {
        failed = true;
        console.error(event.error.message);
    });

    function upload(owner, vertices, indices, records) {
        const buffers = [];
        function buffer(size, flags, data) {
            if (size > device.limits.maxBufferSize) throw Error('Device buffer limit');
            const b = device.createBuffer({size, usage:flags | usage.COPY_DST});
            buffers.push(b);
            if (data) device.queue.writeBuffer(b, 0, data);
            return b;
        }
        const count = records.byteLength / 32;
        try {
            const vertex = buffer(vertices.byteLength, usage.VERTEX, vertices);
            const index = buffer(indices.byteLength, usage.INDEX, indices);
            const view = buffer(112, usage.UNIFORM);
            const items = buffer(records.byteLength, usage.STORAGE, records);
            const entry = (buffer,binding) => ({binding, resource:{buffer}});
            const output = device.createBindGroup({layout:render.getBindGroupLayout(0),
                entries:[entry(view,0),entry(items,1)]});
            batches.set(owner, {buffers,vertex,index,view,items,output,count,
                                indexCount:indices.byteLength / 4});
            return true;
        } catch (err) {
            for (const b of buffers) b.destroy();
            return false;
        }
    }

    function draw(owner, uniforms) {
        const b = batches.get(owner);
        if (!b || failed) return false;
        const {width,height} = context.canvas;
        if (!width || !height || Math.max(width,height) > device.limits.maxTextureDimension2D)
            return false;
        if (!depth || depth.width !== width || depth.height !== height) {
            depth?.destroy();
            color?.destroy();
            color = device.createTexture({size:[width,height], format,
                usage:GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.TEXTURE_BINDING});
            source = device.createBindGroup({layout:present.getBindGroupLayout(0),
                entries:[{binding:2,resource:color.createView()}]});
            depth = device.createTexture({size:[width,height], format:'depth24plus',
                                          usage:GPUTextureUsage.RENDER_ATTACHMENT});
        }
        device.queue.writeBuffer(b.view, 0, uniforms);
        const encoder = device.createCommandEncoder();
        const raster = encoder.beginRenderPass({
            colorAttachments:[{view:color.createView(), loadOp:'clear', storeOp:'store',
                clearValue:[uniforms[16],uniforms[17],uniforms[18],1]}],
            depthStencilAttachment:{view:depth.createView(), depthLoadOp:'clear',
                                    depthClearValue:1, depthStoreOp:'discard'}
        });
        raster.setPipeline(render);
        raster.setBindGroup(0, b.output);
        raster.setVertexBuffer(0, b.vertex);
        raster.setIndexBuffer(b.index, 'uint32');
        raster.drawIndexed(b.indexCount, b.count);
        raster.end();
        const display = encoder.beginRenderPass({colorAttachments:[{
            view:context.getCurrentTexture().createView(), loadOp:'clear', storeOp:'store',
            clearValue:[0,0,0,1]
        }]});
        display.setPipeline(present);
        display.setBindGroup(0, source);
        display.draw(3);
        display.end();
        device.queue.submit([encoder.finish()]);
        return true;
    }

    function release(owner) {
        const batch = batches.get(owner);
        if (batch) for (const b of batch.buffers) b.destroy();
        batches.delete(owner);
    }

    return {
        backend:'webgpu', upload, draw, release,
        mode:() => failed ? 0 : 2,
        update(owner, first, records) {
            const batch = batches.get(owner);
            if (!batch || failed) return false;
            device.queue.writeBuffer(batch.items, first * 32, records);
            return true;
        },
        close() {
            for (const key of batches.keys()) release(key);
            depth?.destroy();
            color?.destroy();
            context.unconfigure();
            device.destroy();
        }
    };
}
