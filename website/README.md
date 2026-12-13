# Ardor website

Marketing and documentation site for the Ardor pedal, built with
[Astro](https://astro.build/). It is a static site deployed to GitHub Pages at
`https://balazsbencs.github.io/ardor/` by
[`.github/workflows/pages.yml`](../.github/workflows/pages.yml).

## Highlights

- **Headliner** uses two transparent Blender renders. The front view in
  `src/components/home/Headliner.astro` has the Presets capture baked in.
  Native radio controls switch the other screen captures in perspective.
  The angled view appears in the closing section and the documentation.
- **Device screens** use real LVGL captures from `src/assets/device/`.
  The interactive manual uses a separate top view and simulated controls.
- **Generated effects reference** — `scripts/gen-effects.mjs` reads the
  manager's authoritative catalog
  ([`apps/manager/src/effects/catalog.v1.json`](../apps/manager/src/effects/catalog.v1.json))
  at build time, so block names, parameters, ranges, and defaults always match
  the firmware.

## Develop

```sh
nvm use            # Node 24 (see ../.nvmrc)
npm install
npm run dev        # http://localhost:4321/ardor
```

## Scripts

| Command | Purpose |
| --- | --- |
| `npm run dev` | Local dev server. |
| `npm run build` | Static build into `dist/`. |
| `npm run check` | `astro check` (type/template diagnostics). |
| `npm run test:links` | Verify every internal link in `dist/` resolves. |
| `npm run gen` | Regenerate `src/data/effects.generated.json` from the catalog. |

`gen` runs automatically before `dev`, `build`, and `check`.

## Structure

```
src/
  components/        Nav, Footer, DeviceScreen, ParamTable …
    screens/         Live recreations of the on-device LVGL screens
  data/              site config, feature copy, effect descriptions, generated catalog
  layouts/           BaseLayout, DocsLayout
  lib/               url() base-path helper, typed effects accessor
  pages/             index.astro + docs/*
  assets/            Pedal renders and device captures
  styles/            tokens.css (design tokens), global.css
public/              favicon, og image
```

## Notes

- The GitHub Pages base path is `/ardor`; always build links with the `url()`
  helper in `src/lib/url.ts` so they resolve both in dev and in production.
- Fonts (Saira Condensed, Saira, IBM Plex Mono) are self-hosted via
  `@fontsource` — no external CDN requests.
