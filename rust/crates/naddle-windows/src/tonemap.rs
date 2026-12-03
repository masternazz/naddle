//! Draws an HDR capture (scRGB, half-float) into the BGRA8 picture the converter takes.
//!
//! The input is linear with BT.709 primaries and 1.0 = 80 nits. SDR white (what Windows shows
//! SDR content at, `white` nits) becomes 1.0; values up to [`KNEE`] are left alone, brighter
//! ones roll off smoothly towards 1.0 by the brightest channel, so hues hold; then the sRGB
//! curve. So SDR content looks as it does in an SDR capture and HDR highlights are not clipped.

use crate::CapabilityError;
use windows::Win32::Graphics::Direct3D::Fxc::D3DCompile;
use windows::Win32::Graphics::Direct3D::{D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, ID3DBlob};
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Dxgi::Common::{DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_SAMPLE_DESC};
use windows::core::{Interface, PCSTR, s};

/// Linear level (SDR white = 1.0) where the roll-off starts.
pub(crate) const KNEE: f32 = 0.9;

const SOURCE: &str = "
cbuffer C : register(b0) { float scale; };
Texture2D<float4> source : register(t0);
float4 vs_main(uint id : SV_VertexID) : SV_Position {
    // One triangle that covers the whole target.
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1);
}
float3 encode(float3 c) {
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}
float4 ps_main(float4 position : SV_Position) : SV_Target {
    // Out of gamut is negative: clipped. The upper limit keeps infinities out of the maths.
    float3 c = min(max(source.Load(int3(position.xy, 0)).rgb, 0) * scale, 1000);
    float m = max(c.r, max(c.g, c.b));
    if (m > KNEE) {
        float room = 1 - KNEE;
        c *= (KNEE + room * (1 - exp(-(m - KNEE) / room))) / m;
    }
    return float4(encode(saturate(c)), 1);
}
";

fn compile(entry: PCSTR, target: PCSTR) -> Result<Vec<u8>, CapabilityError> {
    let text = format!("static const float KNEE = {KNEE};\n{SOURCE}");
    let mut code: Option<ID3DBlob> = None;
    let mut errors: Option<ID3DBlob> = None;
    // SAFETY: the source outlives the call; the blobs are read within their own length.
    unsafe {
        let result = D3DCompile(
            text.as_ptr().cast(),
            text.len(),
            s!("tonemap"),
            None,
            None,
            entry,
            target,
            0,
            0,
            &mut code,
            Some(&mut errors),
        );
        if let Err(error) = result {
            let detail = errors.map_or_else(String::new, |blob| {
                let bytes = std::slice::from_raw_parts(
                    blob.GetBufferPointer().cast(),
                    blob.GetBufferSize(),
                );
                String::from_utf8_lossy(bytes).into_owned()
            });
            return Err(CapabilityError(format!(
                "tone map shader: {error} {detail}"
            )));
        }
        let code = code.ok_or_else(|| CapabilityError("no shader code".into()))?;
        Ok(
            std::slice::from_raw_parts(code.GetBufferPointer().cast(), code.GetBufferSize())
                .to_vec(),
        )
    }
}

/// A half-float texture a pass can read, and a test or the generated source can draw into.
pub(crate) fn hdr_texture(
    device: &ID3D11Device,
    width: u32,
    height: u32,
) -> Result<ID3D11Texture2D, CapabilityError> {
    let description = D3D11_TEXTURE2D_DESC {
        Width: width,
        Height: height,
        MipLevels: 1,
        ArraySize: 1,
        Format: DXGI_FORMAT_R16G16B16A16_FLOAT,
        SampleDesc: DXGI_SAMPLE_DESC {
            Count: 1,
            Quality: 0,
        },
        Usage: D3D11_USAGE_DEFAULT,
        BindFlags: (D3D11_BIND_RENDER_TARGET.0 | D3D11_BIND_SHADER_RESOURCE.0) as u32,
        CPUAccessFlags: 0,
        MiscFlags: 0,
    };
    let mut texture = None;
    // SAFETY: the description is complete and the output pointer valid.
    unsafe { device.CreateTexture2D(&description, None, Some(&mut texture))? };
    texture.ok_or_else(|| CapabilityError("no texture".into()))
}

pub(crate) struct ToneMap {
    context: ID3D11DeviceContext,
    device: ID3D11Device,
    vertex: ID3D11VertexShader,
    pixel: ID3D11PixelShader,
    constants: ID3D11Buffer,
    /// Views of the capture's few pictures, kept with their textures so an address is never
    /// reused while its view is cached.
    inputs: Vec<(ID3D11Texture2D, ID3D11ShaderResourceView)>,
    output: Option<(ID3D11Texture2D, ID3D11RenderTargetView)>,
}

impl ToneMap {
    /// Compiles the shaders (once per pass) for `device`. SDR white starts at 80 nits.
    pub fn new(device: &ID3D11Device) -> Result<Self, CapabilityError> {
        let vertex_code = compile(s!("vs_main"), s!("vs_5_0"))?;
        let pixel_code = compile(s!("ps_main"), s!("ps_5_0"))?;
        let description = D3D11_BUFFER_DESC {
            ByteWidth: 16,
            Usage: D3D11_USAGE_DEFAULT,
            BindFlags: D3D11_BIND_CONSTANT_BUFFER.0 as u32,
            ..Default::default()
        };
        let (mut vertex, mut pixel, mut constants) = (None, None, None);
        // SAFETY: the bytecode and description are complete; the outputs are valid locals.
        let context = unsafe {
            device.CreateVertexShader(&vertex_code, None, Some(&mut vertex))?;
            device.CreatePixelShader(&pixel_code, None, Some(&mut pixel))?;
            device.CreateBuffer(&description, None, Some(&mut constants))?;
            device.GetImmediateContext()?
        };
        let missing = || CapabilityError("no shader object".into());
        let mut pass = Self {
            context,
            device: device.clone(),
            vertex: vertex.ok_or_else(missing)?,
            pixel: pixel.ok_or_else(missing)?,
            constants: constants.ok_or_else(missing)?,
            inputs: Vec::new(),
            output: None,
        };
        pass.set_white(80.0);
        Ok(pass)
    }

    /// Where SDR white sits, in nits.
    pub fn set_white(&mut self, nits: f32) {
        let values = [80.0 / nits.max(1.0), 0.0, 0.0, 0.0];
        // SAFETY: the data is 16 bytes, the size of the buffer.
        unsafe {
            self.context
                .UpdateSubresource(&self.constants, 0, None, values.as_ptr().cast(), 0, 0);
        }
    }

    /// Draws `source` (half-float, shader-readable) into `target` (BGRA8, a render target),
    /// from the top-left corner and as far as the smaller of the two reaches.
    pub fn draw(
        &mut self,
        source: &ID3D11Texture2D,
        target: &ID3D11Texture2D,
    ) -> Result<(), CapabilityError> {
        let input = match self
            .inputs
            .iter()
            .find(|(t, _)| t.as_raw() == source.as_raw())
        {
            Some((_, view)) => view.clone(),
            None => {
                let mut view = None;
                // SAFETY: a view of a live texture on this device.
                unsafe {
                    self.device
                        .CreateShaderResourceView(source, None, Some(&mut view))?
                };
                let view = view.ok_or_else(|| CapabilityError("no input view".into()))?;
                if self.inputs.len() >= 6 {
                    self.inputs.remove(0);
                }
                self.inputs.push((source.clone(), view.clone()));
                view
            }
        };
        if self
            .output
            .as_ref()
            .is_none_or(|(t, _)| t.as_raw() != target.as_raw())
        {
            let mut view = None;
            // SAFETY: a view of a live render-target texture on this device.
            unsafe {
                self.device
                    .CreateRenderTargetView(target, None, Some(&mut view))?
            };
            let view = view.ok_or_else(|| CapabilityError("no output view".into()))?;
            self.output = Some((target.clone(), view));
        }
        let output = self.output.as_ref().map(|(_, view)| view.clone());
        let mut size = D3D11_TEXTURE2D_DESC::default();
        // SAFETY: plain state calls on the device's own context with live objects; the pass ends
        // by unbinding both textures so the video processor and the capture can use them.
        unsafe {
            target.GetDesc(&mut size);
            self.context
                .IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            self.context.IASetInputLayout(None);
            self.context.VSSetShader(&self.vertex, None);
            self.context.PSSetShader(&self.pixel, None);
            self.context
                .PSSetConstantBuffers(0, Some(&[Some(self.constants.clone())]));
            self.context.PSSetShaderResources(0, Some(&[Some(input)]));
            self.context.OMSetRenderTargets(Some(&[output]), None);
            self.context.OMSetBlendState(None, None, u32::MAX);
            self.context.RSSetViewports(Some(&[D3D11_VIEWPORT {
                Width: size.Width as f32,
                Height: size.Height as f32,
                MaxDepth: 1.0,
                ..Default::default()
            }]));
            self.context.Draw(3, 0);
            self.context.PSSetShaderResources(0, Some(&[None]));
            self.context.OMSetRenderTargets(Some(&[None]), None);
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::video::{create_device, create_staging, create_texture};
    use windows::Win32::Graphics::Dxgi::Common::DXGI_FORMAT_B8G8R8A8_UNORM;

    /// Round to nearest half-float; the test values are all in the normal range.
    fn half(value: f32) -> u16 {
        if value == 0.0 {
            return 0;
        }
        let bits = value.to_bits();
        let sign = (bits >> 16) as u16 & 0x8000;
        let exponent = ((bits >> 23) & 0xff) as i32 - 127 + 15;
        let mantissa = (bits & 0x7f_ffff) + 0x1000;
        // A rounding carry bumps the exponent, which the addition handles.
        sign | (((exponent as u32) << 10) + (mantissa >> 13)) as u16
    }

    fn encode(linear: f32) -> f32 {
        if linear <= 0.003_130_8 {
            linear * 12.92
        } else {
            1.055 * linear.powf(1.0 / 2.4) - 0.055
        }
    }

    fn decode(value: f32) -> f32 {
        if value <= 0.04045 {
            value / 12.92
        } else {
            ((value + 0.055) / 1.055).powf(2.4)
        }
    }

    /// Runs one row of scRGB pixels through the pass at `white` nits; returns BGRA8 as RGB.
    /// None where this machine has no Direct3D device.
    fn run(pixels: &[[f32; 3]], white: f32) -> Option<Vec<[u8; 3]>> {
        let (device, context) = create_device().ok()?;
        let mut pass = ToneMap::new(&device).ok()?;
        pass.set_white(white);
        let width = pixels.len() as u32;
        let source = hdr_texture(&device, width, 1).ok()?;
        let data: Vec<u16> = pixels
            .iter()
            .flat_map(|p| [half(p[0]), half(p[1]), half(p[2]), half(1.0)])
            .collect();
        let target = create_texture(&device, width, 1, DXGI_FORMAT_B8G8R8A8_UNORM).ok()?;
        let staging = create_staging(&device, width, 1, DXGI_FORMAT_B8G8R8A8_UNORM).ok()?;
        // SAFETY: the data covers the whole texture; the mapped row holds `width` pixels until Unmap.
        unsafe {
            context.UpdateSubresource(&source, 0, None, data.as_ptr().cast(), width * 8, 0);
            pass.draw(&source, &target).ok()?;
            context.CopyResource(&staging, &target);
            let mut mapped = D3D11_MAPPED_SUBRESOURCE::default();
            context
                .Map(&staging, 0, D3D11_MAP_READ, 0, Some(&mut mapped))
                .ok()?;
            let bytes = std::slice::from_raw_parts(mapped.pData.cast::<u8>(), width as usize * 4);
            let out = bytes.chunks_exact(4).map(|p| [p[2], p[1], p[0]]).collect();
            context.Unmap(&staging, 0);
            Some(out)
        }
    }

    fn near(got: u8, want: f32) -> bool {
        (f32::from(got) - want * 255.0).abs() <= 2.0
    }

    #[test]
    fn black_stays_black_and_sdr_content_is_unchanged_at_any_white_level() {
        for white in [80.0f32, 200.0, 480.0] {
            let gain = white / 80.0;
            let grey = |s: f32| [decode(s) * gain; 3];
            let Some(out) = run(
                &[
                    [0.0; 3],
                    grey(0.5),
                    grey(0.25),
                    [0.5 * gain; 3],
                    [-0.3, 0.0, 0.0],
                ],
                white,
            ) else {
                return;
            };
            assert_eq!(out[0], [0, 0, 0], "black at {white} nits");
            assert!(near(out[1][0], 0.5), "{out:?} mid grey at {white} nits");
            assert!(near(out[2][1], 0.25), "{out:?} dark grey at {white} nits");
            assert!(
                near(out[3][2], encode(0.5)),
                "{out:?} 0.5 linear at {white} nits"
            );
            assert_eq!(out[4], [0, 0, 0], "negative is clipped");
        }
    }

    #[test]
    fn highlights_roll_off_without_going_backwards_and_keep_their_hue() {
        let steps: Vec<[f32; 3]> = (0..400).map(|i| [i as f32 * 0.05; 3]).collect();
        let colours = [
            [6.0, 2.0, 0.5],
            [3.0, 0.0, 0.0],
            [0.2, 4.0, 1.0],
            [1.0, 0.5, 0.25],
        ];
        let at_knee = [KNEE * 2.5; 3];
        let Some(out) = run(
            &[&steps[..], &colours, &[at_knee, [10.0; 3]]].concat(),
            200.0,
        ) else {
            return;
        };
        let (ramp, rest) = out.split_at(steps.len());
        // Per channel as well as the grey ramp: the output never decreases as the input grows.
        assert!(
            ramp.windows(2).all(|w| w[1][0] >= w[0][0]),
            "ramp went down"
        );
        for (i, c) in colours.iter().enumerate() {
            let o = rest[i].map(f32::from);
            for (x, y) in [(0, 1), (1, 2), (0, 2)] {
                assert!(c[x] < c[y] || o[x] >= o[y], "{c:?} became {o:?}");
            }
        }
        assert!(
            rest[0][0] > rest[0][1] && rest[0][1] > rest[0][2],
            "order kept"
        );
        assert!(
            rest[1][0] > 200 && rest[1][1] == 0 && rest[1][2] == 0,
            "pure red stays red"
        );
        // 4 times white is brighter than white at the knee, and 10 times no darker than 4 times.
        let four = ramp[(4.0f32 * 2.5 / 0.05) as usize][0];
        assert!(four > rest[4][0], "{four} vs knee {}", rest[4][0]);
        assert!(rest[5][0] >= four);
    }
}
