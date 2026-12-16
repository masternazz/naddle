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

  it("takes the fresh value of the three fields the Add-ons page writes, unless the draft changed it", async () => {
    const config = await api.settings();
    const first = { ...config, overlay: { ...config.overlay, enabled: false }, voice_clip: { ...config.voice_clip, enabled: false },
      defaults: { ...config.defaults, voice: { ...config.defaults.voice, noise_suppression: false } } };
    vi.spyOn(api, "settings").mockResolvedValueOnce(first);
    const run = async (action: () => Promise<void>) => { await action(); return true; };
    const { result } = renderHook(() => useConfig(run as never));
    await waitFor(() => expect(result.current.draft).not.toBeNull());
    const fresh = { ...first, addons_note_pending: false, overlay: { ...first.overlay, enabled: true }, voice_clip: { ...first.voice_clip, enabled: true },
      defaults: { ...first.defaults, voice: { ...first.defaults.voice, noise_suppression: true } } };
    vi.spyOn(api, "settings").mockResolvedValue(fresh);
    const save = vi.spyOn(api, "saveSettings").mockResolvedValue();
    // Only the overlay is changed in the draft; the other two are untouched.
    act(() => result.current.setDraft({ ...first, overlay: { ...first.overlay, enabled: false, dot: false } }));
    await act(async () => { await result.current.save(); });
    const sent = save.mock.calls[0][0];
    expect(sent.overlay.enabled).toBe(true); // draft equals saved: fresh wins
    expect(sent.voice_clip.enabled).toBe(true);
    expect(sent.defaults.voice.noise_suppression).toBe(true);
    expect(sent.addons_note_pending).toBe(false);
    // Now the draft changes the overlay switch: the draft wins.
    act(() => result.current.setDraft({ ...result.current.saved!, overlay: { ...result.current.saved!.overlay, enabled: !result.current.saved!.overlay.enabled } }));
    const want = !result.current.saved!.overlay.enabled;
    await act(async () => { await result.current.save(); });
    expect(save.mock.calls[1][0].overlay.enabled).toBe(want);
  });
});
