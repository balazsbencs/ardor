import { screen } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

import type { UpdateStatus } from "../api/types";
import { AppShell } from "../app/AppShell";
import * as deviceSession from "../connection/deviceSession";
import { renderWithProviders } from "../test/render";
import { SettingsDialog } from "./SettingsDialog";

const { DeviceSessionProvider } = deviceSession;

describe("global settings", () => {
  beforeEach(() => localStorage.clear());
  afterEach(() => vi.restoreAllMocks());

  it("opens from the gear and persists the selected Panel palette", async () => {
    const user = userEvent.setup();
    const { container } = renderWithProviders(
      <DeviceSessionProvider><AppShell /></DeviceSessionProvider>,
    );

    await user.click(screen.getByRole("button", { name: "Open settings" }));
    expect(await screen.findByRole("heading", { name: "Settings" })).toBeInTheDocument();

    await user.click(screen.getByRole("button", { name: "Ink" }));
    expect(container.querySelector(".app-shell")).toHaveStyle("--lamp: #5fd0e8");
    expect(container.querySelector(".app-shell")).toHaveStyle("--faint: #7e8fa3");
    expect(container.querySelector(".app-shell")).toHaveStyle("--disabled: #4d5b6b");
    expect(document.querySelector(".portal-surface")).toHaveStyle("--lamp: #5fd0e8");
    expect(document.querySelector(".portal-surface")).not.toHaveClass("app-shell");
    expect(localStorage.getItem("ardor-manager.palette")).toBe("ink");
  });

  it("keeps the four palettes and names the Slate source", async () => {
    const user = userEvent.setup();
    renderWithProviders(<DeviceSessionProvider><AppShell /></DeviceSessionProvider>);
    await user.click(screen.getByRole("button", { name: "Open settings" }));
    for (const name of ["Slate", "Ink", "Sodium", "Nord"]) expect(await screen.findByRole("button", { name })).toBeInTheDocument();
    expect(screen.getByText(/Slate uses the pedal's Lamp Black values\./)).toBeInTheDocument();
    expect(document.querySelector(".eyebrow")).toBeNull();
  });

  it("explains that Wi-Fi setup needs a connected pedal", async () => {
    const user = userEvent.setup();
    renderWithProviders(<DeviceSessionProvider><AppShell /></DeviceSessionProvider>);

    await user.click(screen.getByRole("button", { name: "Open settings" }));
    await user.click(await screen.findByRole("button", { name: "Wi-Fi" }));

    expect(screen.getByText("Connect to a pedal first")).toBeInTheDocument();
  });

  it("locks Manager during an OTA install and restores Settings on failure", async () => {
    const user = userEvent.setup();
    const available: UpdateStatus = {
      state: "available", enabled: true, installedVersion: "0.1.130",
      baseVersion: "0.1.54", updaterVersion: "0.1.54",
      available: {
        version: "0.1.131", tag: "v0.1.131", releaseUrl: "https://example.com/release",
        bundleSize: 1024, reflashRequired: false, prerelease: true,
      },
    };
    const getUpdateStatus = vi.fn<() => Promise<UpdateStatus>>()
      .mockResolvedValueOnce(available)
      .mockResolvedValue({ ...available, state: "failed", errorMessage: "Release verification failed." });
    const installUpdate = vi.fn(async () => ({ ...available, state: "downloading" }));
    vi.spyOn(deviceSession, "useDeviceSession").mockReturnValue({
      status: "connected",
      device: { capabilities: { softwareUpdate: true } },
      client: { getUpdateStatus, installUpdate },
    } as unknown as deviceSession.DeviceSessionValue);
    vi.spyOn(window, "confirm").mockReturnValue(true);
    const onOpenChange = vi.fn();
    renderWithProviders(<SettingsDialog open onOpenChange={onOpenChange} palette="slate" onPaletteChange={() => {}} />);

    await user.click(screen.getByRole("button", { name: "Updates" }));
    expect(await screen.findByText("Ardor 0.1.131 Beta")).toBeInTheDocument();
    await user.click(await screen.findByRole("button", { name: "Install & restart" }));

    expect(installUpdate).toHaveBeenCalledWith("0.1.131");
    const overlay = screen.getByRole("dialog", { name: "Updating Ardor" });
    expect(overlay).toHaveFocus();
    expect(screen.getByRole("status")).toHaveTextContent("Downloading the release…");
    expect(screen.queryByRole("button")).not.toBeInTheDocument();
    await user.keyboard("{Escape}");
    expect(onOpenChange).not.toHaveBeenCalled();

    expect(await screen.findByRole("alert", {}, { timeout: 3500 })).toHaveTextContent("Release verification failed.");
    expect(screen.getByRole("button", { name: "Close settings" })).toBeEnabled();
  });

  it("shows the blocking OTA overlay when opening Updates during an active install", async () => {
    const user = userEvent.setup();
    const downloading: UpdateStatus = {
      state: "downloading", enabled: true, installedVersion: "0.1.130",
      baseVersion: "0.1.54", updaterVersion: "0.1.54",
    };
    const getUpdateStatus = vi.fn<() => Promise<UpdateStatus>>()
      .mockResolvedValueOnce(downloading)
      .mockResolvedValue({ ...downloading, state: "failed", errorMessage: "Checksum mismatch." });
    vi.spyOn(deviceSession, "useDeviceSession").mockReturnValue({
      status: "connected",
      device: { capabilities: { softwareUpdate: true } },
      client: { getUpdateStatus },
    } as unknown as deviceSession.DeviceSessionValue);
    renderWithProviders(<SettingsDialog open onOpenChange={() => {}} palette="slate" onPaletteChange={() => {}} />);

    await user.click(screen.getByRole("button", { name: "Updates" }));

    expect(await screen.findByRole("dialog", { name: "Updating Ardor" })).toBeInTheDocument();
    expect(screen.getByRole("status")).toHaveTextContent("Downloading the release…");
    expect(await screen.findByRole("alert", {}, { timeout: 3500 })).toHaveTextContent("Checksum mismatch.");
  });

  it("shows the blocking OTA overlay in AppShell for an update started on the pedal", async () => {
    const downloading: UpdateStatus = {
      state: "verifying", enabled: true, installedVersion: "0.1.130",
      baseVersion: "0.1.54", updaterVersion: "0.1.54",
    };
    const getUpdateStatus = vi.fn<() => Promise<UpdateStatus>>().mockResolvedValue(downloading);
    vi.spyOn(deviceSession, "useDeviceSession").mockReturnValue({
      status: "connected",
      baseUrl: "http://ardor.local",
      device: { capabilities: { softwareUpdate: true } },
      client: { getUpdateStatus },
      models: [],
      irs: [],
      reverbIrs: [],
      supportsReverbIrs: false,
      presets: [],
      busy: { save: false, apply: false, upload: false },
      needsTokenFocus: false,
      connect: vi.fn(),
      disconnect: vi.fn(),
      selectLocation: vi.fn(),
      refreshAssets: vi.fn(),
      refreshAssetUsage: vi.fn(),
      refreshPresets: vi.fn(),
      saveCurrent: vi.fn(),
      applyCurrent: vi.fn(),
      uploadAsset: vi.fn(),
    } as unknown as deviceSession.DeviceSessionValue);

    renderWithProviders(<AppShell />);

    expect(await screen.findByRole("dialog", { name: "Updating Ardor" })).toBeInTheDocument();
    expect(screen.getByRole("status")).toHaveTextContent("Verifying the signed release…");
  });
});
