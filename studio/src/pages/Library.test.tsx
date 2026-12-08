import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { App } from "../App";
import { api } from "../lib/host";

// The demo clips are shared by every test in this file: only the rename test changes one, "clip 4".
afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

describe("rename", () => {
  it("renames with F2 and Enter, finds the new name, and Esc leaves the name alone", async () => {
    const rename = vi.spyOn(api, "rename");
    render(<App />);
    fireEvent.click(screen.getByRole("button", { name: "Library" }));
    fireEvent.click(await screen.findByRole("button", { name: /clip 4/ }));
    fireEvent.keyDown(window, { key: "F2" });
    const field = screen.getByRole("textbox", { name: "Clip name" });
    expect(field).toHaveProperty("value", "Desktop clip 4");
    fireEvent.change(field, { target: { value: "  boss fight  " } });
    fireEvent.keyDown(field, { key: "Enter" });
    await screen.findByRole("region", { name: "boss fight" });
    expect(rename).toHaveBeenCalledWith(expect.stringContaining("clip-3.mp4"), "boss fight");

    fireEvent.click(screen.getByRole("button", { name: "Rename" }));
    fireEvent.change(screen.getByRole("textbox", { name: "Clip name" }), { target: { value: "never mind" } });
    fireEvent.keyDown(screen.getByRole("textbox", { name: "Clip name" }), { key: "Escape" });
    expect(screen.queryByRole("textbox", { name: "Clip name" })).toBeNull();
    expect(rename).toHaveBeenCalledTimes(1);

    fireEvent.change(screen.getByRole("searchbox", { name: "Search clips" }), { target: { value: "boss" } });
    expect(screen.getByRole("button", { name: /boss fight/ })).toBeTruthy();
    expect(screen.queryByRole("button", { name: /clip 1/ })).toBeNull();
  });
});

describe("edits", () => {
  it("lists an edit under its original with an Edited tag", async () => {
    render(<App />);
    fireEvent.click(screen.getByRole("button", { name: "Library" }));
    await screen.findByRole("button", { name: /best bit/ });
    const cards = [...document.querySelectorAll<HTMLElement>("[data-path]")].map((card) => card.textContent ?? "");
    const edit = cards.findIndex((text) => text.startsWith("best bit"));
    expect(cards[edit - 1]).toMatch(/^clip 1/);
    expect(cards[edit]).toContain("Edited");
  });
});

describe("sessions", () => {
  it("puts a header over each play session", async () => {
    render(<App />);
    fireEvent.click(screen.getByRole("button", { name: "Library" }));
    expect(await screen.findByRole("heading", { name: /· Deadlock · \d\d:\d\d · 2 clips$/ })).toBeTruthy();
    expect(screen.getByRole("heading", { name: /· Rocket League · \d\d:\d\d · 1 clip$/ })).toBeTruthy();
  });
});
