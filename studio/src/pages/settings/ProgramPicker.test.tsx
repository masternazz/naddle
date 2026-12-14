import { cleanup, fireEvent, render, screen, within } from "@testing-library/react";
import { useState } from "react";
import { afterEach, expect, it, vi } from "vitest";
import { ProgramPicker } from "./ProgramPicker";

afterEach(cleanup);

function Picker({ start, playing, onLook = () => {} }: { start: string[]; playing: string[] | null; onLook?: () => void }) {
  const [value, setValue] = useState(start);
  return (
    <ProgramPicker label="Music programs, one per line" placeholder="Spotify.exe" rows={2}
      value={value} onChange={setValue} playing={playing} onLook={onLook} />
  );
}

it("offers what is playing and not listed yet, adds it on a click, and still takes typing", () => {
  const onLook = vi.fn();
  render(<Picker start={["Spotify.exe", ""]} playing={["chrome.exe", "spotify.exe", "TIDAL.exe"]} onLook={onLook} />);
  const box = screen.getByLabelText("Music programs, one per line") as HTMLTextAreaElement;
  const offered = within(screen.getByRole("group", { name: "Playing sound now" }));
  expect(offered.getAllByRole("button").map((b) => b.textContent)).toEqual(["chrome.exe", "TIDAL.exe", "Look again"]);
  fireEvent.click(offered.getByRole("button", { name: "TIDAL.exe" }));
  expect(box.value).toBe("Spotify.exe\nTIDAL.exe");
  expect(offered.queryByRole("button", { name: "TIDAL.exe" })).toBeNull();
  fireEvent.change(box, { target: { value: "Spotify.exe\nfoobar2000.exe" } });
  expect(box.value).toBe("Spotify.exe\nfoobar2000.exe");
  fireEvent.click(offered.getByRole("button", { name: "Look again" }));
  expect(onLook).toHaveBeenCalledTimes(1);
});

it("says so when nothing else is playing, and nothing before Windows has answered", () => {
  const { rerender } = render(<Picker start={["Spotify.exe"]} playing={null} />);
  expect(screen.queryByText("Nothing else is playing sound.")).toBeNull();
  expect(screen.getByRole("button", { name: "Look again" })).toBeTruthy();
  rerender(<Picker start={["Spotify.exe"]} playing={["Spotify.exe"]} />);
  expect(screen.getByText("Nothing else is playing sound.")).toBeTruthy();
});
