import type { AudioDevice } from "../lib/contracts";

/**
 * A device picker. The value saved is the endpoint ID, which is what the recorder opens. A saved
 * device that is not connected stays listed, marked as such. `devices` is null until the list has
 * loaded, so nothing is marked missing before then.
 */
export function DeviceSelect({ label, devices, input, value, onChange }: {
  label: string;
  devices: AudioDevice[] | null;
  input: boolean;
  value: string | null;
  onChange: (next: string | null) => void;
}) {
  const names = (devices ?? []).filter((device) => device.input === input);
  const fallback = names.find((device) => device.default);
  const missing = devices !== null && value !== null && !names.some((device) => device.id === value);
  return (
    <label>
      {label}
      <select value={value ?? ""} onChange={(e) => onChange(e.target.value || null)}>
        <option value="">{fallback ? `Windows default (${fallback.name})` : "Windows default"}</option>
        {names.map((device) => (
          <option key={device.id} value={device.id}>{device.name}</option>
        ))}
        {missing && <option value={value}>Saved device (not connected)</option>}
      </select>
    </label>
  );
}
