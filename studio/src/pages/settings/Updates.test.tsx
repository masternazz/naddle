import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "../../lib/host";
import { Updates } from "./Updates";

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

const check = () => fireEvent.click(screen.getByRole("button", { name: "Check for updates" }));

describe("updates", () => {
  it("asks GitHub only when the button is pressed, with the switch's choice", async () => {
    const ask = vi.spyOn(api, "checkUpdate").mockResolvedValue(null);
    render(<Updates testVersions={false} onTestVersions={() => {}} />);
    expect(await screen.findByText("Naddle 0.5.0")).toBeTruthy();
    expect(ask).not.toHaveBeenCalled();
    check();
    expect(await screen.findByText("You have the newest version.")).toBeTruthy();
    expect(ask).toHaveBeenCalledWith(false);
  });

  it("shows the release notes as text, never as HTML", async () => {
    vi.spyOn(api, "checkUpdate").mockResolvedValue({ version: "0.5.1-alpha.1", notes: "<b>bold</b><img src=x>" });
    const { container } = render(<Updates testVersions onTestVersions={() => {}} />);
    check();
    expect(await screen.findByText("Naddle 0.5.1-alpha.1 is available.")).toBeTruthy();
    expect(screen.getByText("<b>bold</b><img src=x>")).toBeTruthy();
    expect(container.querySelector("b, img")).toBeNull();
  });

  it("says in plain words when the check fails", async () => {
    vi.spyOn(api, "checkUpdate").mockRejectedValue("Could not reach the server (error 12007)");
    render(<Updates testVersions onTestVersions={() => {}} />);
    check();
    expect((await screen.findByRole("alert")).textContent).toBe("Could not check: Could not reach the server (error 12007)");
  });

  it("shows the download and says why it did not update", async () => {
    vi.spyOn(api, "checkUpdate").mockResolvedValue({ version: "0.5.1", notes: "" });
    let fail: (reason: string) => void = () => {};
    const install = vi.spyOn(api, "installUpdate").mockImplementation((_version, onProgress) => {
      onProgress(0.42);
      return new Promise((_, reject) => (fail = reject));
    });
    render(<Updates testVersions onTestVersions={() => {}} />);
    check();
    fireEvent.click(await screen.findByRole("button", { name: "Update now" }));
    expect(install).toHaveBeenCalledWith("0.5.1", expect.any(Function));
    expect(await screen.findByText("42%")).toBeTruthy();
    expect(screen.getByRole("button", { name: "Downloading…" })).toHaveProperty("disabled", true);
    fail("The download does not match its checksum on GitHub. Nothing was installed.");
    expect((await screen.findByRole("alert")).textContent).toContain("Not updated: The download does not match");
    expect(screen.getByRole("button", { name: "Update now" })).toHaveProperty("disabled", false);
  });
});
