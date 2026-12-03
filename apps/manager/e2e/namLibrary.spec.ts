import { expect, test } from "@playwright/test";

import { defaultState, mockApi } from "./mockApi";

test("identifies same-named captures and navigates the model choices with one tab stop", async ({ page }) => {
  const state = defaultState();
  const pack = "Dumble ODS 102/Studio A/Close Mic";
  state.assets.models.push(...["Bright.nam", "Warm.nam"].map((filename, index) => {
    const id = `${pack}/${filename}`;
    return {
      id, kind: "model" as const, filename, path: `models/${id}`, sizeBytes: 1200,
      displayName: "Studio Lead", favoriteRank: index + 1,
    };
  }));
  await mockApi(page, state);
  await page.goto("/");
  await page.getByRole("group", { name: /^Glass Clean,/ }).click();
  await expect(page.getByText("Search NAM models", { exact: true })).toBeVisible();

  const picker = page.getByRole("radiogroup", { name: "NAM model" });
  const bright = picker.getByRole("radio", { name: /Studio Lead Bright\.nam/ });
  const warm = picker.getByRole("radio", { name: /Studio Lead Warm\.nam/ });
  const current = picker.getByRole("radio", { name: "Glass Clean" });
  await expect(bright).toBeVisible();
  await expect(warm).toBeVisible();
  await expect(current).toHaveAttribute("tabindex", "0");
  await expect(picker.locator('[tabindex="0"]')).toHaveCount(1);

  await current.press("ArrowRight");
  await expect(bright).toBeFocused();
  await expect(bright).toHaveAttribute("aria-checked", "true");
  await bright.press("ArrowDown");
  await expect(warm).toBeFocused();
  await expect(warm).toHaveAttribute("aria-checked", "true");
  await expect(picker.locator('[tabindex="0"]')).toHaveCount(1);
});
