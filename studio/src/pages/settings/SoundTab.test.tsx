import { cleanup, fireEvent, render, screen, within } from "@testing-library/react";
import { useRef, useState } from "react";
import { afterEach, expect, it, vi } from "vitest";
import type { SoundSwitches } from "../../lib/channels";
import type { AudioChannel, Config } from "../../lib/contracts";
import { api } from "../../lib/host";
import { SaveSound, SoundTab } from "./SoundTab";

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

function Page({ start }: { start: Config }) {
  const [draft, setDraft] = useState(start);
  return <SaveSound draft={draft} setDraft={setDraft} />;
}

const wav = (bytes: string) => new File([bytes], "ding.wav", { type: "audio/wav" });

it("plays, takes your own WAV, refuses anything else in words, and goes back to the default", async () => {
  const config = await api.settings();
  const play = vi.spyOn(api, "playSaveSound").mockResolvedValue();
  const choose = vi.spyOn(api, "chooseSaveSound");
  render(<Page start={{ ...config, save_sound: true, save_sound_volume: 70, own_save_sound: false }} />);
  expect(screen.getByText("The Naddle sound.")).toBeTruthy();
  fireEvent.change(screen.getByRole("slider", { name: /Volume/ }), { target: { value: "40" } });
  fireEvent.click(screen.getByRole("button", { name: "Play" }));
  expect(play).toHaveBeenCalledWith(40, false);

  const file = screen.getByLabelText("Sound file");
  fireEvent.change(file, { target: { files: [wav("not a sound")] } });
  expect((await screen.findByRole("alert")).textContent).toContain("This is not a WAV file.");
  expect(screen.queryByRole("button", { name: "Use the default sound" })).toBeNull();

  fireEvent.change(file, { target: { files: [wav("RIFF....WAVE")] } });
  await screen.findByText("Your own sound.");
  expect(choose).toHaveBeenCalledTimes(2);
  expect(screen.queryByRole("alert")).toBeNull();
  fireEvent.click(screen.getByRole("button", { name: "Play" }));
  expect(play).toHaveBeenLastCalledWith(40, true);

  fireEvent.click(screen.getByRole("button", { name: "Use the default sound" }));
  expect(screen.getByText("The Naddle sound.")).toBeTruthy();
});

it("refuses a file over 2 MB before reading it", async () => {
  const config = await api.settings();
  const choose = vi.spyOn(api, "chooseSaveSound");
  render(<Page start={{ ...config, save_sound: true }} />);
  const big = new File([new Uint8Array((2 << 20) + 1)], "long.wav");
  fireEvent.change(screen.getByLabelText("Sound file"), { target: { files: [big] } });
  expect((await screen.findByRole("alert")).textContent).toContain("larger than 2 MB");
  expect(choose).not.toHaveBeenCalled();
});

function SoundPage({ start }: { start: Config }) {
  const [draft, setDraft] = useState<Config | null>(start);
  const kept = useRef<AudioChannel[] | null>(null);
  const switches = useRef<SoundSwitches | null>(null);
  return <SoundTab draft={draft!} setDraft={setDraft} devices={[]} kept={kept} switches={switches} />;
}

it("has a music list beside voice chat, offers only what is on neither list and not a game, and looks again", async () => {
  const config = await api.settings();
  const overrides = { replay_seconds: null, frames_per_second: null, bitrate_bits_per_second: null, microphone: null, system_audio: null, output_height: null, hide_overlay: false };
  const start: Config = {
    ...config,
    profiles: [
      { name: "Aim", matcher: { FileName: "AIM.exe" }, overrides },
      { name: "Hunt", matcher: { ExactPath: "D:\\Games\\Hunt\\hunt.exe" }, overrides },
    ],
  };
  const look = vi.spyOn(api, "playingPrograms")
    .mockResolvedValueOnce(["aim.exe", "Discord.exe", "hunt.exe", "Spotify.exe", "vlc.exe"])
    .mockResolvedValueOnce(["TIDAL.exe"]);
  render(<SoundPage start={start} />);
  expect(screen.getByLabelText("Automatic: game, voice chat, music and microphone")).toBeTruthy();
  const music = screen.getByLabelText("Music programs, one per line") as HTMLTextAreaElement;
  expect(music.value).toBe("Spotify.exe");
  expect(screen.getByText(/the first running program on each list gets its own track/)).toBeTruthy();
  await screen.findAllByRole("button", { name: "vlc.exe" });
  const [voice, offer] = screen.getAllByRole("group", { name: "Playing sound now" });
  // On a list already, or a game with a profile: its sound would land on two tracks, so neither list offers it.
  for (const group of [voice, offer]) {
    expect(within(group).getAllByRole("button").map((b) => b.textContent)).toEqual(["vlc.exe", "Look again"]);
  }
  fireEvent.click(within(offer).getByRole("button", { name: "vlc.exe" }));
  expect(music.value).toBe("Spotify.exe\nvlc.exe");
  expect(within(voice).queryByRole("button", { name: "vlc.exe" })).toBeNull();
  expect(screen.getAllByText("Nothing else is playing sound.")).toHaveLength(2);
  fireEvent.click(within(offer).getByRole("button", { name: "Look again" }));
  await screen.findAllByRole("button", { name: "TIDAL.exe" });
  expect(look).toHaveBeenCalledTimes(2);
  fireEvent.click(screen.getByLabelText("Separate tracks for game, voice chat, music and microphone"));
  expect(screen.queryByLabelText("Music programs, one per line")).toBeNull();
});

it("offers what is playing for a program channel of your own", async () => {
  vi.spyOn(api, "playingPrograms").mockResolvedValue(["TIDAL.exe"]);
  render(<SoundPage start={await api.settings()} />);
  fireEvent.click(screen.getByLabelText("My own channels"));
  // The plain start: Game, Voice chat, Music, Microphone; two of them are program channels.
  const lists = screen.getAllByLabelText("Programs, one per line") as HTMLTextAreaElement[];
  expect(lists.length).toBe(2);
  expect(lists[1].value).toBe("Spotify.exe");
  const offers = await screen.findAllByRole("button", { name: "TIDAL.exe" });
  fireEvent.click(offers[1]);
  expect(lists[1].value).toBe("Spotify.exe\nTIDAL.exe");
});

it("shows no list, only Look again, when Windows does not answer", async () => {
  const look = vi.spyOn(api, "playingPrograms").mockRejectedValue(new Error("no answer"));
  render(<SoundPage start={await api.settings()} />);
  await vi.waitFor(() => expect(look).toHaveBeenCalledTimes(1));
  await Promise.resolve();
  expect(screen.queryByText("Nothing else is playing sound.")).toBeNull();
  expect(screen.queryByRole("button", { name: "game.exe" })).toBeNull();
  expect(screen.getAllByRole("button", { name: "Look again" }).length).toBe(2);
});
