import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { useState } from "react";
import { afterEach, expect, it, vi } from "vitest";
import type { Config } from "../../lib/contracts";
import { api } from "../../lib/host";
import { SaveSound } from "./SoundTab";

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
