import { MAX_CHANNELS } from "../../lib/contracts";
import type { AudioChannel, AudioDevice, ChannelSource } from "../../lib/contracts";
import { trackNote } from "../../lib/channels";
import { DeviceSelect } from "../DeviceSelect";
import { ProgramPicker } from "./ProgramPicker";

const kindOf = (source: ChannelSource) => (source === "Game" ? "Game" : "Programs" in source ? "Programs" : "Output" in source ? "Output" : "Input");

function sourceOfKind(kind: string): ChannelSource {
  return kind === "Game" ? "Game" : kind === "Programs" ? { Programs: [] } : kind === "Output" ? { Output: null } : { Input: null };
}

export function ChannelList({ channels, devices, onChange, offer, playing, onLook }: {
  channels: AudioChannel[];
  devices: AudioDevice[] | null;
  onChange: (next: AudioChannel[]) => void;
  /** What the mixer programs found on this PC suggest, or null. */
  offer: { found: string[]; channels: AudioChannel[] } | null;
  /** The programs playing sound now, for a program channel; null until asked. */
  playing: string[] | null;
  onLook: () => void;
}) {
  const edit = (at: number, change: Partial<AudioChannel>) =>
    onChange(channels.map((channel, i) => (i === at ? { ...channel, ...change } : channel)));
  const move = (at: number, by: number) => {
    const next = [...channels];
    [next[at], next[at + by]] = [next[at + by], next[at]];
    onChange(next);
  };
  const changeKind = (at: number, kind: string) =>
    // Input devices are usually a microphone, so they start as one.
    edit(at, { source: sourceOfKind(kind), voice: kind === "Input" });

  return (
    <fieldset>
      <legend>My channels</legend>
      <p className="note">Each channel is its own track in the clip. The order here is the order of the tracks.</p>
      {channels.map((channel, at) => {
        const source = channel.source;
        const kind = kindOf(source);
        return (
          <div className="channel" key={at} role="group" aria-label={`Channel ${at + 1}`}>
            <label>
              Name
              <input value={channel.name} maxLength={40} required onChange={(e) => edit(at, { name: e.target.value })} />
            </label>
            <label>
              Source
              <select value={kind} onChange={(e) => changeKind(at, e.target.value)}>
                <option value="Game">The game</option>
                <option value="Programs">Chosen programs</option>
                <option value="Output">An output device (what it plays)</option>
                <option value="Input">An input device (microphone)</option>
              </select>
            </label>
            {typeof source === "object" && "Programs" in source && (
              <ProgramPicker label="Programs, one per line" placeholder="Spotify.exe" rows={2} value={source.Programs}
                onChange={(next) => edit(at, { source: { Programs: next } })} playing={playing} onLook={onLook} />
            )}
            {typeof source === "object" && "Output" in source && (
              <DeviceSelect label="Output device" devices={devices} input={false} value={source.Output}
                onChange={(next) => edit(at, { source: { Output: next } })} />
            )}
            {typeof source === "object" && "Input" in source && (
              <DeviceSelect label="Input device" devices={devices} input={true} value={source.Input}
                onChange={(next) => edit(at, { source: { Input: next } })} />
            )}
            <label className="check">
              <input type="checkbox" checked={channel.voice} onChange={(e) => edit(at, { voice: e.target.checked })} />
              This is my microphone
            </label>
            <div className="channel-actions">
              <button type="button" aria-label={`Move ${channel.name} up`} disabled={at === 0} onClick={() => move(at, -1)}>Up</button>
              <button type="button" aria-label={`Move ${channel.name} down`} disabled={at === channels.length - 1} onClick={() => move(at, 1)}>Down</button>
              <button type="button" aria-label={`Remove ${channel.name}`} disabled={channels.length === 1}
                onClick={() => onChange(channels.filter((_, i) => i !== at))}>Remove</button>
            </div>
          </div>
        );
      })}
      <button type="button" disabled={channels.length >= MAX_CHANNELS}
        onClick={() => onChange([...channels, { name: `Channel ${channels.length + 1}`, source: { Programs: [] }, record: true, in_mix: true, volume_percent: 100, delay_ms: 0, voice: false }])}>
        Add a channel
      </button>
      {channels.length >= MAX_CHANNELS && <p className="note">Up to {MAX_CHANNELS} channels.</p>}
      <p className="note">{trackNote(channels)}</p>
      {offer && (
        <button type="button" onClick={() => onChange(offer.channels)}>Use my {offer.found.join(" and ")} channels</button>
      )}
      <p className="note">Record, In mix and volume are on the Replay page, and change while you record.</p>
    </fieldset>
  );
}
