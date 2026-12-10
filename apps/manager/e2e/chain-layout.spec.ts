import { expect, test } from "@playwright/test";

import { defaultState, mockApi } from "./mockApi";

test("keeps both Dual Rig lanes reachable inside the stage", async ({ page }) => {
  await page.setViewportSize({ ...page.viewportSize()!, height: 720 });
  const state = defaultState();
  const preset = state.presets["0:0"];
  const [first, second] = preset.blocks;
  preset.blocks = [{
    id: "split",
    type: "dualRig",
    enabled: true,
    asset: "",
    params: {},
    lanes: { left: { blocks: [first] }, right: { blocks: [second] } },
  }];
  await mockApi(page, state);
  await page.goto("/");

  const chain = page.getByRole("region", { name: "Signal chain" });
  const upperCard = chain.locator(".rig__lane").first().getByRole("group");
  const lowerCard = chain.locator(".rig__lane").last().getByRole("group");
  await expect(upperCard).toBeVisible();
  await expect(lowerCard).toBeVisible();

  const bounds = await chain.evaluate((element) => {
    const viewport = element.getBoundingClientRect();
    const stage = element.parentElement!.getBoundingClientRect();
    return {
      top: viewport.top - stage.top,
      bottom: stage.bottom - viewport.bottom,
      scrollHeight: element.scrollHeight,
      clientHeight: element.clientHeight,
    };
  });
  expect(bounds.top, "chain starts below the stage header").toBeGreaterThanOrEqual(-1);
  expect(bounds.bottom, "chain ends above the action bar").toBeGreaterThanOrEqual(-1);
  expect(bounds.scrollHeight, "split lanes scroll inside the stage").toBeGreaterThan(bounds.clientHeight);

  await upperCard.scrollIntoViewIfNeeded();
  await expect(upperCard).toBeInViewport({ ratio: 0.95 });
  await lowerCard.scrollIntoViewIfNeeded();
  await expect(lowerCard).toBeInViewport({ ratio: 0.95 });
});
