#![no_std]

mod runtime;
mod subscription;

use core::{
    future::poll_fn,
    net::{Ipv6Addr, SocketAddr},
    num::NonZeroU8,
    task::Poll,
};
use embassy_futures::select::{Either, select};
use embassy_time::{Duration, Timer, with_timeout};
use rs_matter::{
    BasicCommData, DevCommData, Matter,
    attest::DeviceAttestation,
    basic_info::BasicInfoConfig,
    cert::CertRef,
    crypto::{
        CanonAeadKeyRef, CanonPkcPublicKey, CanonPkcPublicKeyRef, CanonPkcSecretKey,
        CanonPkcSecretKeyRef, Crypto, PublicKey, SecretKey, SigningSecretKey,
        backend::rustcrypto::RustCrypto,
    },
    error::{Error, ErrorCode},
    pairing::Spake2pVerifierPassword,
    persist::{CASE_RESUMPTION_KEY, KvBlobStore},
    sc::case::CaseInitiator,
    tlv::TLVElement,
    transport::{
        exchange::Exchange,
        network::{Address, NetworkReceive, NetworkSend, NoNetwork},
        session::PeerMrpParams,
    },
};

unsafe extern "C" {
    fn matter_load(key: *const core::ffi::c_char, buf: *mut u8, capacity: usize) -> usize;
    fn matter_enroll(public: *const u8, buf: *mut u8, capacity: usize) -> usize;
    fn matter_save(key: *const core::ffi::c_char, buf: *const u8, length: usize) -> bool;
    fn matter_target(fabric: u64, node: u64);
    fn matter_remote(address: *mut u8) -> u16;
    fn matter_confirm(address: *const u8, port: u16) -> bool;
    fn matter_pending() -> bool;
    fn matter_receive(buf: *mut u8, capacity: usize) -> usize;
    fn matter_send(
        address: *const u8,
        port: u16,
        buf: *const u8,
        length: usize,
    ) -> core::ffi::c_int;
    fn matter_state(state: *const core::ffi::c_char, detail: u32);
}

fn state(name: &'static core::ffi::CStr, detail: u32) {
    unsafe { matter_state(name.as_ptr(), detail) }
}

// Controller only. No PASE window, device attestation endpoint or responder.
struct NoAttestation;
impl DeviceAttestation for NoAttestation {
    fn cert_declaration(&self) -> &[u8] {
        &[]
    }
    fn pai(&self) -> &[u8] {
        &[]
    }
    fn dac(&self) -> &[u8] {
        &[]
    }
    fn dac_pub_key(&self) -> CanonPkcPublicKeyRef<'_> {
        CanonPkcPublicKeyRef::new(&[0; 65])
    }
    fn dac_priv_key(&self) -> CanonPkcSecretKeyRef<'_> {
        CanonPkcSecretKeyRef::new(&[0; 32])
    }
}

// Only one peer on this dedicated Thread network. The C socket checks the
// address and port against the current or previously authenticated endpoint.
#[derive(Clone, Copy, PartialEq)]
struct Thread(Address);
impl Thread {
    fn resolve() -> Option<Self> {
        let mut ip = [0; 16];
        let port = unsafe { matter_remote(ip.as_mut_ptr()) };
        (port != 0).then(|| {
            Self(Address::Udp(SocketAddr::new(
                Ipv6Addr::from(ip).into(),
                port,
            )))
        })
    }
}
impl NetworkSend for Thread {
    async fn send_to(&mut self, data: &[u8], addr: Address) -> Result<(), Error> {
        let Address::Udp(SocketAddr::V6(peer)) = addr else {
            return Err(ErrorCode::NoNetworkInterface.into());
        };
        if addr != self.0 {
            return Err(ErrorCode::NoNetworkInterface.into());
        }
        // CASE can be prepared during the child update. The radio only
        // accepts the request once Thread confirms the peer's address.
        loop {
            match unsafe {
                matter_send(
                    peer.ip().octets().as_ptr(),
                    peer.port(),
                    data.as_ptr(),
                    data.len(),
                )
            } {
                1 => return Ok(()),
                0 => Timer::after_millis(10).await,
                _ => return Err(ErrorCode::NoNetworkInterface.into()),
            }
        }
    }
}
impl NetworkReceive for Thread {
    async fn wait_available(&mut self) -> Result<(), Error> {
        poll_fn(|_| {
            if unsafe { matter_pending() } {
                Poll::Ready(Ok(()))
            } else {
                Poll::Pending
            }
        })
        .await
    }
    async fn recv_from(&mut self, bytes: &mut [u8]) -> Result<(usize, Address), Error> {
        self.wait_available().await?;
        let len = unsafe { matter_receive(bytes.as_mut_ptr(), bytes.len()) };
        if len == 0 {
            return Err(ErrorCode::InvalidData.into());
        }
        Ok((len, self.0))
    }
}

type Backend = RustCrypto<'static, runtime::Random>;

// Only the SDK's CASE resumption record is persisted here. No active session
// keys, message counters or subscription IDs are restored on a new boot.
struct CaseCache;
impl KvBlobStore for CaseCache {
    fn load<'a>(&mut self, key: u16, buf: &'a mut [u8]) -> Result<Option<&'a [u8]>, Error> {
        if key != CASE_RESUMPTION_KEY {
            return Err(ErrorCode::Invalid.into());
        }
        let n = unsafe { matter_load(c"case-v1".as_ptr(), buf.as_mut_ptr(), buf.len()) };
        match n {
            0 => Ok(None),
            n if n <= buf.len() => Ok(Some(&buf[..n])),
            _ => Err(ErrorCode::Failure.into()),
        }
    }
    fn store(&mut self, key: u16, data: &[u8], _buf: &mut [u8]) -> Result<(), Error> {
        if key != CASE_RESUMPTION_KEY {
            return Err(ErrorCode::Invalid.into());
        }
        if !unsafe { matter_save(c"case-v1".as_ptr(), data.as_ptr(), data.len()) } {
            return Err(ErrorCode::Failure.into());
        }
        Ok(())
    }
    fn remove(&mut self, key: u16, buf: &mut [u8]) -> Result<(), Error> {
        self.store(key, &[], buf)
    }
}

struct Peer {
    fabric: NonZeroU8,
    node: u64,
}

fn configure(matter: &Matter<'_>, crypto: &Backend) -> Result<Peer, Error> {
    // NVS adds the device-local key ahead of the USB payload. It never leaves
    // the NanoC6. All integers in the setup message are big-endian.
    let mut blob = [0u8; 1200];
    let mut n = unsafe { matter_load(c"controller-v1".as_ptr(), blob.as_mut_ptr(), blob.len()) };
    let new = n == 0;
    if new {
        let key = crypto.generate_secret_key()?;
        let mut priv_key = CanonPkcSecretKey::new();
        let mut pub_key = CanonPkcPublicKey::new();
        key.write_canon(&mut priv_key)?;
        key.pub_key()?.write_canon(&mut pub_key)?;
        blob[..32].copy_from_slice(priv_key.access());
        n = 32
            + unsafe {
                matter_enroll(
                    pub_key.access().as_ptr(),
                    blob[32..].as_mut_ptr(),
                    blob.len() - 32,
                )
            };
    }
    if !(78..=blob.len()).contains(&n) {
        return Err(ErrorCode::InvalidData.into());
    }
    let number = |i| u64::from_be_bytes(blob[i..i + 8].try_into().unwrap());
    let fabric = number(32);
    let node = number(40);
    let local = number(48);
    let vendor = u16::from_be_bytes([blob[56], blob[57]]);
    let ipk = CanonAeadKeyRef::try_new(&blob[58..74])?;
    let root_len = u16::from_be_bytes([blob[74], blob[75]]) as usize;
    let noc_len = u16::from_be_bytes([blob[76], blob[77]]) as usize;
    if 78 + root_len + noc_len != n || node == 0 || node == local {
        return Err(ErrorCode::InvalidData.into());
    }
    let (root, noc) = blob[78..n].split_at(root_len);
    let private = CanonPkcSecretKeyRef::try_new(&blob[..32])?;
    let mut public = CanonPkcPublicKey::new();
    crypto
        .secret_key(private)?
        .pub_key()?
        .write_canon(&mut public)?;
    if CertRef::new(TLVElement::new(noc)).pubkey()? != public.access() {
        return Err(ErrorCode::InvalidData.into());
    }
    let idx = matter.with_state(|st| -> Result<_, Error> {
        let f = st
            .fabrics
            .add(crypto, private, root, noc, &[], Some(ipk), vendor, local)?;
        if f.node_id() != local || f.compressed_fabric_id() != fabric {
            return Err(ErrorCode::InvalidData.into());
        }
        Ok(f.fab_idx())
    })?;
    if new && !unsafe { matter_save(c"controller-v1".as_ptr(), blob.as_ptr(), n) } {
        return Err(ErrorCode::InvalidState.into());
    }
    if !new {
        matter.with_state(|s| s.resumption.load_persist(matter.kv(CaseCache)))?;
    }
    unsafe { matter_target(fabric, node) };
    Ok(Peer { fabric: idx, node })
}

async fn connect(
    matter: &Matter<'_>,
    crypto: &Backend,
    network: Thread,
    remote: &Peer,
) -> Result<u32, Error> {
    let exchange = Exchange::initiate_plaintext(matter.transport(), crypto, network.0).await?;
    // The first Sigma may wait for the battery-powered remote's next poll.
    let mrp = PeerMrpParams {
        sii: Some(8000),
        sai: Some(500),
        sat: Some(4000),
    };
    CaseInitiator::perform(
        matter,
        exchange,
        crypto,
        remote.fabric,
        remote.node,
        Some(&mrp),
    )
    .await?;
    matter.with_state(|s| s.resumption.store_persist(matter.kv(CaseCache)))?;
    if let Address::Udp(SocketAddr::V6(addr)) = network.0
        && !unsafe { matter_confirm(addr.ip().octets().as_ptr(), addr.port()) }
    {
        return Err(ErrorCode::Failure.into());
    }
    matter
        .with_state(|s| {
            s.sessions
                .get_for_node(remote.fabric, remote.node)
                .map(|s| s.id)
        })
        .ok_or(ErrorCode::NoSession.into())
}

async fn session(
    matter: &Matter<'_>,
    crypto: &Backend,
    network: Thread,
    peer: &Peer,
) -> Result<(), Error> {
    state(c"case", 0);
    let id = with_timeout(
        Duration::from_secs(55),
        connect(matter, crypto, network, peer),
    )
    .await
    .map_err(|_| ErrorCode::RxTimeout)??;
    subscription::run(matter, crypto, id).await
}

async fn serve(matter: &Matter<'_>, crypto: &Backend, peer: Peer) {
    loop {
        state(c"waiting", 0);
        let network = loop {
            if let Some(net) = Thread::resolve() {
                break net;
            }
            Timer::after_millis(10).await;
        };
        let lost = async {
            while Some(network) == Thread::resolve() {
                Timer::after_secs(2).await;
            }
            Err(Error::from(ErrorCode::NoNetworkInterface))
        };
        let result = match select(
            matter.run(crypto, network, network, NoNetwork),
            select(session(matter, crypto, network, &peer), lost),
        )
        .await
        {
            Either::First(r) | Either::Second(Either::First(r) | Either::Second(r)) => r,
        };
        state(c"retry", result.err().map_or(0, |e| e.code() as u32));
        if let Err(e) = matter.reset_transport() {
            state(c"failed", e.code() as u32);
            return;
        }
        Timer::after_secs(3).await;
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn bilresa_controller() {
    let config = BasicInfoConfig::new();
    let matter = Matter::new(
        &config,
        DevCommData::Passcode(BasicCommData {
            password: Spake2pVerifierPassword::new(),
            discriminator: 0,
        }),
        &NoAttestation,
        53142,
    );
    let crypto = RustCrypto::new(runtime::Random, CanonPkcSecretKeyRef::new(&[0; 32]));
    match configure(&matter, &crypto) {
        Ok(peer) => runtime::run(serve(&matter, &crypto, peer)),
        Err(e) => state(c"failed", e.code() as u32),
    }
}
