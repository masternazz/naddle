import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, describe, expect, it, vi } from "vitest";
import { DeviceSelect } from "./DeviceSelect";
import type { AudioDevice } from "../lib/contracts";

afterEach(cleanup);

const devices: AudioDevice[] = [
  { id: "{0.0.1.00000000}.mic-a", name: "USB Mic", input: true, default: true },
  { id: "{0.0.1.00000000}.mic-b", name: "Headset Mic", input: true, default: false },
  { id: "{0.0.0.00000000}.spk", name: "Speakers", input: false, default: true },
];

describe("device picker", () => {
  it("saves the endpoint ID of the microphone picked, not its name", () => {
    const onChange = vi.fn();
    render(<DeviceSelect label="Microphone" devices={devices} input={true} value={null} onChange={onChange} />);
    fireEvent.change(screen.getByLabelText("Microphone"), { target: { value: "{0.0.1.00000000}.mic-b" } });
    expect(onChange).toHaveBeenCalledWith("{0.0.1.00000000}.mic-b");
  });

  it("marks a saved ID that is not connected, and only once the list has loaded", () => {
    const { rerender } = render(
      <DeviceSelect label="Microphone" devices={null} input={true} value="gone" onChange={() => {}} />,
    );
    expect(screen.queryByText("Saved device (not connected)")).toBeNull();
    rerender(<DeviceSelect label="Microphone" devices={devices} input={true} value="gone" onChange={() => {}} />);
    expect(screen.getByText("Saved device (not connected)")).toBeTruthy();
  });
});
