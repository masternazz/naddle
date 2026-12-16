import { act, renderHook, waitFor } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "../lib/host";
import { useConfig } from "./useConfig";

afterEach(() => vi.restoreAllMocks());

describe("useConfig", () => {
  it("saves the editor's latest Save as, not the copy from when Settings opened", async () => {
    const config = await api.settings();
    vi.spyOn(api, "settings").mockResolvedValueOnce(config);
    const run = vi.fn(async (action: () => Promise<void>) => {
      await action();
      return true;
    });
    const { result } = renderHook(() => useConfig(run as never));
    await waitFor(() => expect(result.current.draft).not.toBeNull());
    const meanwhile = { share: true, max_megabytes: 8, height: 480 };
    vi.spyOn(api, "settings").mockResolvedValue({ ...config, edit_choices: meanwhile });
    const save = vi.spyOn(api, "saveSettings").mockResolvedValue();
    await act(async () => {
      await result.current.save();
    });
    expect(save.mock.calls[0][0].edit_choices).toEqual(meanwhile);
  });

  it("says whether the save worked", async () => {
    const run = async (action: () => Promise<void>) => {
      try { await action(); return true; } catch { return false; }
    };
    const { result } = renderHook(() => useConfig(run as never));
    await waitFor(() => expect(result.current.draft).not.toBeNull());
    const save = vi.spyOn(api, "saveSettings").mockResolvedValueOnce();
    let ok = false;
    await act(async () => { ok = await result.current.save(); });
    expect(ok).toBe(true);
    save.mockRejectedValueOnce(new Error("disk full"));
    await act(async () => { ok = await result.current.save(); });
    expect(ok).toBe(false);
  });

  it("does not write back a first-start flag the file has since cleared", async () => {
    const config = await api.settings();
    vi.spyOn(api, "settings").mockResolvedValueOnce({ ...config, welcome_pending: true });
    const run = async (action: () => Promise<void>) => { await action(); return true; };
    const { result } = renderHook(() => useConfig(run as never));
    await waitFor(() => expect(result.current.draft?.welcome_pending).toBe(true));
    vi.spyOn(api, "settings").mockResolvedValue({ ...config, welcome_pending: false });
    const save = vi.spyOn(api, "saveSettings").mockResolvedValue();
    await act(async () => { await result.current.save(); });
    expect(save.mock.calls[0][0].welcome_pending).toBe(false);
  });

  describe("a first start that ran while Settings was open", () => {
    const setup = async () => {
      const config = await api.settings();
      const pending = { ...config, welcome_pending: true };
      vi.spyOn(api, "settings").mockResolvedValueOnce(pending);
      const run = async (action: () => Promise<void>) => { await action(); return true; };
      const { result } = renderHook(() => useConfig(run as never));
      await waitFor(() => expect(result.current.draft).not.toBeNull());
      vi.spyOn(api, "settings").mockResolvedValue({
        ...config, welcome_pending: false, defaults: { ...config.defaults, output_height: 720, frames_per_second: 24 },
      });
      const save = vi.spyOn(api, "saveSettings").mockResolvedValue();
      return { result, save };
    };

    it("keeps the preset", async () => {
      const { result, save } = await setup();
      act(() => result.current.setDraft((d) => d && { ...d, defaults: { ...d.defaults, replay_seconds: 77 } }));
      await act(async () => { await result.current.save(); });
      const sent = save.mock.calls[0][0].defaults;
      expect(sent.output_height).toEqual(720);
      expect(sent.frames_per_second).toBe(24);
      expect(sent.replay_seconds).toBe(77);
    });

    it("keeps a field the draft changed", async () => {
      const { result, save } = await setup();
      act(() => result.current.setDraft((d) => d && { ...d, defaults: { ...d.defaults, frames_per_second: 30 } }));
      await act(async () => { await result.current.save(); });
      expect(save.mock.calls[0][0].defaults.frames_per_second).toBe(30);
      expect(save.mock.calls[0][0].defaults.output_height).toEqual(720);
    });
  });
});
