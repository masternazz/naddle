import { cleanup, fireEvent, render, screen } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import { DelayInput } from "./AdvancedTab";

afterEach(cleanup);

it("a delay can be typed from its minus sign on", () => {
  const onChange = vi.fn();
  render(<DelayInput value={20} onChange={onChange} />);
  const input = screen.getByRole("spinbutton") as HTMLInputElement;
  // What a number field reports while it holds only a minus sign.
  fireEvent.change(input, { target: { value: "" } });
  expect(onChange).not.toHaveBeenCalled();
  expect(input.value).toBe("");
  fireEvent.change(input, { target: { value: "-900" } });
  expect(onChange).toHaveBeenLastCalledWith(-500);
  expect(input.value).toBe("-900");
  fireEvent.blur(input);
  expect(input.value).toBe("20");
});
