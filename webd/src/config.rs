//! Runtime configuration and CLI parsing for `musicos-webd` (ADR-0103).

use std::net::{IpAddr, Ipv4Addr, SocketAddr};
use std::path::PathBuf;

/// Three-state service exposure mode defined by ADR-0103 D2.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ServiceMode {
    /// Service disabled; exits immediately if invoked.
    Off,
    /// Trusted LAN mode: binds both LAN address and loopback (`127.0.0.1`).
    Lan,
    /// Tunnel-only mode: binds `127.0.0.1` only (for Dropbear `ssh -L`).
    Tunnel,
}

impl ServiceMode {
    pub fn as_str(self) -> &'static str {
        match self {
            ServiceMode::Off => "off",
            ServiceMode::Lan => "lan",
            ServiceMode::Tunnel => "tunnel",
        }
    }

    pub fn parse(s: &str) -> Result<Self, String> {
        match s {
            "off" => Ok(ServiceMode::Off),
            "lan" => Ok(ServiceMode::Lan),
            "tunnel" => Ok(ServiceMode::Tunnel),
            other => Err(format!("invalid --mode '{other}' (expected off|lan|tunnel)")),
        }
    }
}

#[derive(Debug, Clone)]
pub struct Config {
    pub mode: ServiceMode,
    pub lan_ip: Option<IpAddr>,
    pub loopback_ip: IpAddr,
    pub port: u16,
    pub core_sock: PathBuf,
    pub data_dir: PathBuf,
    pub internal_root: PathBuf,
    pub sd_root: PathBuf,
    pub web_root: PathBuf,
    pub model: String,
    pub serial: String,
    pub hostname: String,
    pub high_security: bool,
    pub smoke: bool,
    pub smoke_dir: Option<PathBuf>,
    pub probe_media: bool,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            mode: ServiceMode::Tunnel,
            lan_ip: None,
            loopback_ip: IpAddr::V4(Ipv4Addr::LOCALHOST),
            port: 8080,
            core_sock: PathBuf::from("/run/musicos/core.sock"),
            data_dir: PathBuf::from("/opt3/musicOS/data/web"),
            internal_root: PathBuf::from("/contents/Music"),
            sd_root: PathBuf::from("/contents_ext/MUSIC"),
            web_root: PathBuf::from("/usr/share/musicos/web"),
            model: "NW-ZX300A".to_string(),
            serial: "unknown".to_string(),
            hostname: "musicos".to_string(),
            high_security: true,
            smoke: false,
            smoke_dir: None,
            probe_media: false,
        }
    }
}

impl Config {
    pub fn parse_args<I>(args: I) -> Result<Self, String>
    where
        I: IntoIterator<Item = String>,
    {
        let mut cfg = Self::default();
        let mut it = args.into_iter();
        let _prog = it.next();

        while let Some(arg) = it.next() {
            match arg.as_str() {
                "--mode" => {
                    let v = next_val(&mut it, "--mode")?;
                    cfg.mode = ServiceMode::parse(&v)?;
                }
                "--lan-ip" => {
                    let v = next_val(&mut it, "--lan-ip")?;
                    let ip: IpAddr = v
                        .parse()
                        .map_err(|e| format!("invalid --lan-ip '{v}': {e}"))?;
                    cfg.lan_ip = Some(ip);
                }
                "--loopback-ip" => {
                    let v = next_val(&mut it, "--loopback-ip")?;
                    cfg.loopback_ip = v
                        .parse()
                        .map_err(|e| format!("invalid --loopback-ip '{v}': {e}"))?;
                }
                "--port" => {
                    let v = next_val(&mut it, "--port")?;
                    cfg.port = v
                        .parse()
                        .map_err(|e| format!("invalid --port '{v}': {e}"))?;
                }
                "--core-sock" => {
                    cfg.core_sock = PathBuf::from(next_val(&mut it, "--core-sock")?);
                }
                "--data-dir" => {
                    cfg.data_dir = PathBuf::from(next_val(&mut it, "--data-dir")?);
                }
                "--internal-root" => {
                    cfg.internal_root = PathBuf::from(next_val(&mut it, "--internal-root")?);
                }
                "--sd-root" => {
                    cfg.sd_root = PathBuf::from(next_val(&mut it, "--sd-root")?);
                }
                "--web-root" => {
                    cfg.web_root = PathBuf::from(next_val(&mut it, "--web-root")?);
                }
                "--model" => {
                    cfg.model = next_val(&mut it, "--model")?;
                }
                "--serial" => {
                    cfg.serial = next_val(&mut it, "--serial")?;
                }
                "--hostname" => {
                    cfg.hostname = next_val(&mut it, "--hostname")?;
                }
                "--high-security" => {
                    let v = next_val(&mut it, "--high-security")?;
                    cfg.high_security = v != "0" && v != "false";
                }
                "--smoke" => {
                    cfg.smoke = true;
                }
                "--smoke-dir" => {
                    cfg.smoke_dir = Some(PathBuf::from(next_val(&mut it, "--smoke-dir")?));
                }
                "--probe-media" => {
                    cfg.probe_media = true;
                }
                "-h" | "--help" => {
                    return Err(usage().to_string());
                }
                other => {
                    return Err(format!("unknown argument '{other}'\n\n{}", usage()));
                }
            }
        }
        Ok(cfg)
    }

    /// Compute the socket addresses to bind according to ADR-0103 D2.
    pub fn bind_addrs(&self) -> Result<Vec<SocketAddr>, String> {
        match self.mode {
            ServiceMode::Off => Ok(Vec::new()),
            ServiceMode::Tunnel => Ok(vec![SocketAddr::new(self.loopback_ip, self.port)]),
            ServiceMode::Lan => {
                let mut addrs = Vec::with_capacity(2);
                let lan = self.lan_ip.ok_or_else(|| {
                    "--mode lan requires --lan-ip <wlan0-addr> (never bind 0.0.0.0 blindly)"
                        .to_string()
                })?;
                addrs.push(SocketAddr::new(lan, self.port));
                if lan != self.loopback_ip {
                    addrs.push(SocketAddr::new(self.loopback_ip, self.port));
                }
                Ok(addrs)
            }
        }
    }
}

fn next_val<I: Iterator<Item = String>>(it: &mut I, flag: &str) -> Result<String, String> {
    it.next()
        .ok_or_else(|| format!("{flag} requires a value"))
}

fn usage() -> &'static str {
    "Usage: musicos-webd [OPTIONS]\n\
     \n\
     Options:\n\
       --mode <off|lan|tunnel>   Service exposure mode (default: tunnel)\n\
       --lan-ip <ip>             WLAN IP to bind in lan mode (loopback is also bound)\n\
       --loopback-ip <ip>        Loopback IP (default: 127.0.0.1)\n\
       --port <port>             HTTP listen port (default: 8080)\n\
       --core-sock <path>        musicosd control socket (default: /run/musicos/core.sock)\n\
       --data-dir <path>         Web state/audit dir (default: /opt3/musicOS/data/web)\n\
       --internal-root <path>    Internal music root (default: /contents/Music)\n\
       --sd-root <path>          External SD music root (default: /contents_ext/MUSIC)\n\
       --web-root <path>         Static Web UI directory (default: /usr/share/musicos/web)\n\
       --model <name>            Device model reported in /api/v1/status\n\
       --serial <id>             Device serial reported in /api/v1/status\n\
       --smoke                   Run P0 Linux 3.10.26 compatibility self-test and exit\n\
       --smoke-dir <path>        Writable directory for --smoke file I/O test (default: /tmp)\n\
       --probe-media             During --smoke, also probe internal/SD media mount permissions"
}
