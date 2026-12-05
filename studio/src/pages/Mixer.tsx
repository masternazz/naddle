import { useCallback, useEffect, useRef, useState } from "react";
import type { Run } from "../App";
import { describeSource } from "../lib/channels";
import { api } from "../lib/host";
import type { AudioChannel, AudioDevice, ChannelStatus, HostStatus } from "../lib/contracts";

const SAVE_DELAY_MS = 250;
const POLL_MS = 100;

type Patch = Partial<Pick<AudioChannel, "record" | "in_mix" | "volume_percent">>;

/** Levels are only alive while the recorder is capturing something. */
const recordingNow = (status: HostStatus | null) =>
  status !== null && (["Buffering", "PrivacyMasking"].includes(status.phase) || status.recording_seconds !== null);

/** Saves each change by itself: re-reads the saved settings and changes only the one channel, so nothing else is overwritten. */
function useChannelSaves(run: Run) {
  const pending = useRef(new Map<number, { name: string; patch: Patch }>());
  const timer = useRef<ReturnType<typeof setTimeout>>(undefined);
  // One read-change-save at a time, so a slow save never lets the next read miss it.
  const chain = useRef<Promise<unknown>>(Promise.resolve());
  const flush = useCallback(() => {
    clearTimeout(timer.current);
    chain.current = chain.current.then(async () => {
      const batch = [...pending.current];
      pending.current.clear();
      if (batch.length === 0) return;
      await run(async () => {
        const config = await api.settings();
        const list = config.defaults.channels;
        // A channel renamed or removed since is left alone.
        for (const [at, { name, patch }] of batch) if (list[at]?.name === name) list[at] = { ...list[at], ...patch };
        await api.saveSettings(config);
      });
    });
    return chain.current;
  }, [run]);
  useEffect(() => () => void flush(), [flush]);
  return (at: number, name: string, patch: Patch) => {
    pending.current.set(at, { name, patch: { ...pending.current.get(at)?.patch, ...patch } });
    clearTimeout(timer.current);
    timer.current = setTimeout(flush, SAVE_DELAY_MS);
  };
}

export function Mixer({ status, run }: { status: HostStatus | null; run: Run }) {
  const [channels, setChannels] = useState<AudioChannel[]>([]);
  const [devices, setDevices] = useState<AudioDevice[]>([]);
  const [levels, setLevels] = useState<ChannelStatus[]>([]);
  const queue = useChannelSaves(run);
  const live = recordingNow(status);
  const changes = useRef(0);

  useEffect(() => {
    // Again whenever this window comes to the front: the overlay's panel changes volumes too.
    const read = () => {
      const before = changes.current;
      api.settings().then((config) => {
        if (changes.current === before) setChannels(config.defaults.channels);
      }, () => undefined);
    };
    read();
    api.audioDevices().then(setDevices, () => undefined);
    window.addEventListener("focus", read);
    return () => window.removeEventListener("focus", read);
  }, []);

  // Ten times a second, only while the window is showing and something is recording.
  useEffect(() => {
    if (!live) return setLevels([]);
    let busy = false;
    let id: ReturnType<typeof setInterval> | undefined;
    const tick = () => {
      if (busy) return;
      busy = true;
      api.channelLevels().then(setLevels, () => undefined).finally(() => (busy = false));
    };
    const start = () => {
      clearInterval(id);
      id = undefined;
      if (document.visibilityState !== "visible") return;
      tick();
      id = setInterval(tick, POLL_MS);
    };
    start();
    document.addEventListener("visibilitychange", start);
    return () => {
      document.removeEventListener("visibilitychange", start);
      clearInterval(id);
    };
  }, [live]);

  const change = (at: number, patch: Patch) => {
    changes.current += 1;
    setChannels((list) => list.map((channel, i) => (i === at ? { ...channel, ...patch } : channel)));
    queue(at, channels[at].name, patch);
  };

  // Automatic has no settings to change, so it shows the Host's own channels, levels only.
  const own = channels.length > 0;
  const rows = own ? channels : (status?.channels ?? []);
  if (rows.length === 0) return null;
  const level = (at: number) => (live ? (levels[at]?.level_percent ?? status?.channels[at]?.level_percent ?? 0) : 0);

  return (
    <section className="mixer" aria-labelledby="mixer-title">
      <h2 id="mixer-title">Mixer</h2>
      {rows.map((row, at) => {
        const channel = own ? channels[at] : null;
        return (
          <div className="mix-row" key={at}>
            <div className="mix-name">
              <strong>{row.name}</strong>
              {channel && <span title={describeSource(channel.source, devices, true)}>{describeSource(channel.source, devices)}</span>}
            </div>
            <div className="mix-levels">
              <div className="level" role="meter" aria-label={`${row.name} level`} aria-valuemin={0} aria-valuemax={100} aria-valuenow={level(at)}>
                <div style={{ width: `${level(at)}%` }} />
              </div>
              {channel && (
                <label className="mix-volume">
                  <input type="range" min={0} max={200} step={5} value={channel.volume_percent}
                    aria-label={`${channel.name} volume`}
                    onChange={(e) => change(at, { volume_percent: Number(e.target.value) })} />
                  <span>{channel.volume_percent}%</span>
                </label>
              )}
            </div>
            {channel && (
              <div className="mix-toggles">
                <button type="button" aria-pressed={channel.record} aria-label={`${channel.name} record`}
                  onClick={() => change(at, { record: !channel.record })}>
                  {channel.record ? "Record" : "Off"}
                </button>
                <button type="button" aria-pressed={channel.in_mix} aria-label={`${channel.name} in mix`}
                  onClick={() => change(at, { in_mix: !channel.in_mix })}>
                  {channel.in_mix ? "In mix" : "Not in mix"}
                </button>
              </div>
            )}
          </div>
        );
      })}
      {!live && <p className="note">Levels show while a game is recorded.</p>}
    </section>
  );
}
