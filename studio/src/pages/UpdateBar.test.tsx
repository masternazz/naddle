import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "../lib/host";
import { UpdateBar } from "./UpdateBar";

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

describe("update", () => {
  it("shows the release notes as text, never as HTML", () => {
    const { container } = render(<UpdateBar update={{ version: "0.5.1-alpha.1", notes: "<b>bold</b><img src=x>" }} />);
    expect(screen.getByText("Naddle 0.5.1-alpha.1 is available.")).toBeTruthy();
    expect(screen.getByText("<b>bold</b><img src=x>")).toBeTruthy();
    expect(container.querySelector("b, img")).toBeNull();
  });

  it("shows the download and says why it did not update", async () => {
    let fail: (reason: string) => void = () => {};
    const install = vi.spyOn(api, "installUpdate").mockImplementation((_version, onProgress) => {
      onProgress(0.42);
      return new Promise((_, reject) => (fail = reject));
    });
    render(<UpdateBar update={{ version: "0.5.1", notes: "" }} />);
    fireEvent.click(screen.getByRole("button", { name: "Update now" }));
    expect(install).toHaveBeenCalledWith("0.5.1", expect.any(Function));
    expect(await screen.findByText("42%")).toBeTruthy();
    expect(screen.getByRole("button", { name: "Downloading…" })).toHaveProperty("disabled", true);
    fail("The download does not match its checksum on GitHub. Nothing was installed.");
    expect((await screen.findByRole("alert")).textContent).toContain("Not updated: The download does not match");
    expect(screen.getByRole("button", { name: "Update now" })).toHaveProperty("disabled", false);
  });
});
