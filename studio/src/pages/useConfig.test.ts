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
});
