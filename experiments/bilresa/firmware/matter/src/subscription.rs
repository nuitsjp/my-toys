use super::{Backend, matter_load, matter_save, state};
use embassy_futures::select::{Either, select};
use embassy_time::{Duration, Timer, with_timeout};
use rs_matter::{
    Matter,
    error::{Error, ErrorCode},
    im::{
        AttrPath, AttrResp, EventFilter, EventPath, EventResp, IMStatusCode, ImClient, OpCode,
        PROTO_ID_INTERACTION_MODEL, ReportDataResp, StatusResp, SubscribeEstablished,
        SubscribeOutcome,
    },
    tlv::{FromTLV, TLVElement},
    transport::exchange::Exchange,
};

unsafe extern "C" {
    fn matter_group() -> u8;
    fn matter_report(product: u16, history: u32);
    fn matter_event(endpoint: u16, event: u32, number: u64, count: u8);
}

struct Switch {
    group: u8,
    last: Option<u64>,
    vendor: Option<u16>,
    product: Option<u16>,
}

impl Switch {
    fn report(&mut self, report: &ReportDataResp<'_>, initial: bool) -> Result<(), Error> {
        let mut history = 0;
        if let Some(attrs) = &report.attr_reports {
            for attr in attrs.iter() {
                if let AttrResp::Data(d) = attr?
                    && d.path.endpoint == Some(0)
                    && d.path.cluster == Some(40)
                {
                    match d.path.attr {
                        Some(2) => self.vendor = Some(d.data.u16()?),
                        Some(4) => self.product = Some(d.data.u16()?),
                        _ => (),
                    }
                }
            }
        }
        if let Some(events) = &report.event_reports {
            for event in events.iter() {
                let EventResp::Data(d) = event? else { continue };
                let (Some(ep @ 1..=9), Some(59), Some(id @ 0..=6)) =
                    (d.path.endpoint, d.path.cluster, d.path.event)
                else {
                    continue;
                };
                if self.group != 0 && (ep - 1) / 3 + 1 != self.group as u16 {
                    continue;
                }
                if self.last.is_some_and(|last| d.event_number <= last) {
                    continue;
                }
                self.last = Some(d.event_number);
                let count = if id == 5 || id == 6 {
                    d.data.structure()?.find_ctx(1)?.u8()?
                } else {
                    1
                };
                // A priming report includes the peer's retained switch events.
                // Decode them identically, but never replay them as new input.
                if initial {
                    history += 1;
                } else {
                    unsafe { matter_event(ep, id, d.event_number, count) };
                }
            }
        }
        unsafe { matter_report(self.product.unwrap_or_default(), history) };
        Ok(())
    }

    async fn subscribe(
        &mut self,
        matter: &Matter<'_>,
        crypto: &Backend,
        id: u32,
    ) -> Result<SubscribeEstablished, Error> {
        let attrs = [2, 4].map(|attr| AttrPath {
            endpoint: Some(0),
            cluster: Some(40),
            attr: Some(attr),
            ..Default::default()
        });
        let paths = [1, 2, 3].map(|i| EventPath {
            endpoint: if self.group == 0 {
                None
            } else {
                Some(3 * (self.group as u16 - 1) + i)
            },
            cluster: Some(59),
            is_urgent: Some(true),
            ..Default::default()
        });
        let events = if self.group == 0 {
            &paths[..1]
        } else {
            &paths[..]
        };
        let filter = self
            .last
            .and_then(|n| n.checked_add(1))
            .map(|n| EventFilter {
                node: None,
                event_min: Some(n),
            });
        let exchange = Exchange::initiate_for_session(matter.transport(), crypto, id)?;
        let mut chunk = exchange
            .subscribe_with(|b| {
                b.keep_subs(false)?
                    .min_int_floor(0)?
                    .max_int_ceil(60)?
                    .attr_requests_from(&attrs)?
                    .event_requests_from(events)?
                    .event_filters_from(filter.as_slice())?
                    .fabric_filtered(true)?
                    .end()
            })
            .await?;
        loop {
            self.report(&chunk.response()?, true)?;
            match chunk.complete().await? {
                SubscribeOutcome::NextChunk(next) => chunk = next,
                SubscribeOutcome::Established(est) => {
                    if self.vendor != Some(0x117c) || self.product != Some(0x8000) {
                        return Err(ErrorCode::InvalidData.into());
                    }
                    return Ok(est);
                }
            }
        }
    }

    async fn receive(
        &mut self,
        matter: &Matter<'_>,
        id: u32,
        subscription: u32,
    ) -> Result<(), Error> {
        loop {
            let mut exchange = Exchange::accept(matter.transport()).await?;
            if exchange.id().session_id() != id {
                continue;
            }
            loop {
                let rx = exchange.recv_fetch().await?;
                let meta = rx.meta();
                if meta.proto_id != PROTO_ID_INTERACTION_MODEL
                    || meta.proto_opcode != OpCode::ReportData as u8
                {
                    return Err(ErrorCode::InvalidData.into());
                }
                let report = ReportDataResp::from_tlv(&TLVElement::new(rx.payload()))?;
                let valid = report.subscription_id == Some(subscription);
                let more = report.more_chunks.unwrap_or(false);
                let suppress = report.suppress_response.unwrap_or(false);
                if valid {
                    self.report(&report, false)?;
                }
                exchange.rx_done()?;
                if suppress && valid {
                    exchange.acknowledge().await?;
                } else {
                    exchange
                        .send_with(|_, wb| {
                            StatusResp::write(
                                wb,
                                if valid {
                                    IMStatusCode::Success
                                } else {
                                    IMStatusCode::InvalidSubscription
                                },
                            )?;
                            Ok(Some(OpCode::StatusResponse.into()))
                        })
                        .await?;
                }
                if !valid {
                    break;
                }
                if !more {
                    return Ok(());
                }
            }
        }
    }
}

pub async fn run(matter: &Matter<'_>, crypto: &Backend, id: u32) -> Result<(), Error> {
    // The watermark only moves on verified priming reports. Never write flash
    // during interactive input. The remaining history is still filtered locally.
    let mut buf = [0u8; 8];
    let mut last = match unsafe { matter_load(c"events-v1".as_ptr(), buf.as_mut_ptr(), buf.len()) }
    {
        0 => None,
        8 => Some(u64::from_be_bytes(buf)),
        _ => return Err(ErrorCode::Failure.into()),
    };
    loop {
        let group = unsafe { matter_group() };
        let mut switch = Switch {
            group,
            last,
            vendor: None,
            product: None,
        };
        state(c"subscribe", group.into());
        let est = with_timeout(
            Duration::from_secs(60),
            switch.subscribe(matter, crypto, id),
        )
        .await
        .map_err(|_| ErrorCode::RxTimeout)??;
        if let Some(n) = switch.last
            && last != Some(n)
        {
            let bytes = n.to_be_bytes();
            if !unsafe { matter_save(c"events-v1".as_ptr(), bytes.as_ptr(), bytes.len()) } {
                return Err(ErrorCode::Failure.into());
            }
            last = Some(n);
        }
        state(c"live", est.max_int.into());
        let changed = async {
            while unsafe { matter_group() } == group {
                Timer::after_millis(200).await;
            }
        };
        let listen = async {
            loop {
                let timeout = Duration::from_secs(est.max_int as u64 + 30);
                with_timeout(timeout, switch.receive(matter, id, est.subscription_id))
                    .await
                    .map_err(|_| ErrorCode::RxTimeout)??;
            }
        };
        if let Either::First(result) = select(listen, changed).await {
            return result;
        }
    }
}
