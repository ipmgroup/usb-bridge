// SPDX-License-Identifier: CC0-1.0
//! DAC1 channel 1 (PA4, CN7 pin 9) of the USB IO bridge over libusb (rusb).
//! Vendor control requests on EP0, see fw/src/vendor_ctrl.h.
//!
//! usage: dac info | on [--unbuffered] | off | set VOLTS | code N | ramp [STEPS] [MS]

use std::process::ExitCode;
use std::thread::sleep;
use std::time::{Duration, Instant};

use rusb::{request_type, DeviceHandle, Direction, GlobalContext, Recipient, RequestType};

const VID: u16 = 0x1d50;
const PID: u16 = 0x6171;
const REQ_INFO: u8 = 0x10;
const REQ_ENABLE: u8 = 0x11;
const REQ_DISABLE: u8 = 0x12;
const REQ_SET: u8 = 0x13;
const REQ_GET: u8 = 0x14;
const TIMEOUT: Duration = Duration::from_secs(1);

#[derive(Debug)]
#[allow(dead_code)] // fields are shown through Debug
struct Info {
    version: u8,
    channels: u8,
    bits: u8,
    enabled: bool,
    buffered: bool,
    vdda_mv: u16,
    code: u16,
    trim: u8,
    pin: u8,
}

struct Dac {
    h: DeviceHandle<GlobalContext>,
}

impl Dac {
    fn open() -> Result<Self, String> {
        rusb::open_device_with_vid_pid(VID, PID)
            .map(|h| Dac { h })
            .ok_or_else(|| "1d50:6171 not found or no permission (plugdev?)".to_string())
    }

    fn out(&self, req: u8, value: u16) -> rusb::Result<()> {
        let t = request_type(Direction::Out, RequestType::Vendor, Recipient::Device);
        self.h.write_control(t, req, value, 0, &[], TIMEOUT).map(|_| ())
    }

    fn input(&self, req: u8, buf: &mut [u8]) -> rusb::Result<usize> {
        let t = request_type(Direction::In, RequestType::Vendor, Recipient::Device);
        self.h.read_control(t, req, 0, 0, buf, TIMEOUT)
    }

    fn info(&self) -> rusb::Result<Info> {
        let mut b = [0u8; 12];
        self.input(REQ_INFO, &mut b)?;
        Ok(Info {
            version: b[0],
            channels: b[1],
            bits: b[2],
            enabled: b[3] & 1 != 0,
            buffered: b[3] & 2 != 0,
            vdda_mv: u16::from_le_bytes([b[4], b[5]]),
            code: u16::from_le_bytes([b[6], b[7]]),
            trim: b[8],
            pin: b[9],
        })
    }

    fn enable(&self, buffered: bool) -> rusb::Result<()> {
        self.out(REQ_ENABLE, buffered as u16)
    }

    fn disable(&self) -> rusb::Result<()> {
        self.out(REQ_DISABLE, 0)
    }

    fn set_code(&self, code: u16) -> rusb::Result<()> {
        self.out(REQ_SET, code)
    }

    fn get_code(&self) -> rusb::Result<u16> {
        let mut b = [0u8; 2];
        self.input(REQ_GET, &mut b)?;
        Ok(u16::from_le_bytes(b))
    }

    /// Returns the code written and the voltage it produces.
    fn set_volts(&self, volts: f64) -> rusb::Result<(u16, f64)> {
        let vdda = self.info()?.vdda_mv as f64 / 1000.0;
        let code = (volts / vdda * 4095.0).round().clamp(0.0, 4095.0) as u16;
        self.set_code(code)?;
        Ok((code, code as f64 * vdda / 4095.0))
    }
}

fn run(args: &[String]) -> Result<(), String> {
    let e = |err: rusb::Error| err.to_string();
    let d = Dac::open()?;
    match args.first().map(String::as_str) {
        Some("info") => println!("{:?}", d.info().map_err(e)?),
        Some("on") => {
            d.enable(!args.iter().any(|a| a == "--unbuffered")).map_err(e)?;
            println!("{:?}", d.info().map_err(e)?);
        }
        Some("off") => d.disable().map_err(e)?,
        Some("code") => {
            let s = args.get(1).ok_or("code needs a value")?;
            let code = match s.strip_prefix("0x") {
                Some(h) => u16::from_str_radix(h, 16),
                None => s.parse(),
            }
            .map_err(|x| x.to_string())?;
            d.set_code(code).map_err(e)?;
            println!("code {}", d.get_code().map_err(e)?);
        }
        Some("set") => {
            let v: f64 = args.get(1).ok_or("set needs volts")?.parse().map_err(|x: std::num::ParseFloatError| x.to_string())?;
            let (code, volts) = d.set_volts(v).map_err(e)?;
            println!("code {code} -> {volts:.3} V (readback {})", d.get_code().map_err(e)?);
        }
        Some("ramp") => {
            let steps: u32 = args.get(1).and_then(|s| s.parse().ok()).unwrap_or(64);
            let ms: f64 = args.get(2).and_then(|s| s.parse().ok()).unwrap_or(5.0);
            let t0 = Instant::now();
            let mut n = 0;
            for k in (0..=steps).chain((0..=steps).rev()) {
                d.set_code((k * 4095 / steps) as u16).map_err(e)?;
                sleep(Duration::from_secs_f64(ms / 1000.0));
                n += 1;
            }
            println!("{n} updates in {:.2} s", t0.elapsed().as_secs_f64());
        }
        _ => return Err("usage: dac info | on [--unbuffered] | off | set VOLTS | code N | ramp [STEPS] [MS]".into()),
    }
    Ok(())
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    match run(&args) {
        Ok(()) => ExitCode::SUCCESS,
        Err(msg) => {
            eprintln!("error: {msg}");
            ExitCode::FAILURE
        }
    }
}
