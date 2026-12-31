# Changelog

All notable changes are generated from Conventional Commit messages.

## [0.1.64066298](https://github.com/balazsbencs/ardor/compare/v0.1.64047452...v0.1.64066298) (2026-12-31)

### Bug Fixes

* **release:** preserve CLAP staging and Pi voltage monitoring ([9c3c098](https://github.com/balazsbencs/ardor/commit/9c3c098fbef1eb5a7a29b0fdb7d1a36f4818b6c2))

### Performance Improvements

* **release:** prewarm Buildroot and reuse firmware toolchains ([be7c009](https://github.com/balazsbencs/ardor/commit/be7c009d8abd0e9dabcd9410a5084aa4230617f9))
* **release:** trim Pi kernel, expand pre-kernel layer, and cache CMake/ccache ([59aa5d5](https://github.com/balazsbencs/ardor/commit/59aa5d58704c341b85a65f8e2ed32b3ffd851418))

## [0.1.64047452](https://github.com/balazsbencs/ardor/compare/v0.1.150...v0.1.64047452) (2026-12-31)

### Features

* **device:** add beta firmware releases and pedal reboot ([8f60cec](https://github.com/balazsbencs/ardor/commit/8f60cec309b97eea79f801e049dd94be6d89285d))

## [0.1.150](https://github.com/balazsbencs/ardor/compare/v0.1.149...v0.1.150) (2026-12-22)

### Bug Fixes

* **perf:** preserve stereo transitions, tape snap, inotify fallback, and asset seeding recovery ([558c379](https://github.com/balazsbencs/ardor/commit/558c3793f2e9a6c75b9a09e223c3f8ab5660de87)), references [#195](https://github.com/balazsbencs/ardor/issues/195)
* **perf:** preserve tape stereo-to-mono tail, decouple audio CPU pinning, and fix idle inotify polling ([7683d8a](https://github.com/balazsbencs/ardor/commit/7683d8a9861dd4e5918ea7c1c40729cbe87bca37)), references [#195](https://github.com/balazsbencs/ardor/issues/195)

### Performance Improvements

* **dsp:** optimize EQ, compressor, tape, convolver layout, and DSP flags ([77e291c](https://github.com/balazsbencs/ardor/commit/77e291cb3b2555eacdac5680049c5e81876564cb))
* **os:** isolate audio CPU cores, pin managerd, and stamp asset seeding ([9dddcbc](https://github.com/balazsbencs/ardor/commit/9dddcbc248730fec490fb475786ed2864721c633))
* **ui:** eliminate main-loop polling, thread churn, and redundant LVGL redraws ([bc6b81a](https://github.com/balazsbencs/ardor/commit/bc6b81ae681362ad189f4456043050abe9ad70fa))

## [0.1.149](https://github.com/balazsbencs/ardor/compare/v0.1.146...v0.1.149) (2026-12-21)

### Bug Fixes

* **ci:** fix cached Buildroot base image env and kconfig stamp refresh ([21251a0](https://github.com/balazsbencs/ardor/commit/21251a0e7e36739c9124b2cebeb67e16f42d1f0f))
* **clap:** harden AArch64 denormal guard and retry transient validator warning ([49686d5](https://github.com/balazsbencs/ardor/commit/49686d589f4d79f06d11b07b6e51e5031d2b2e71))

### Performance Improvements

* **boot:** instrument startup and optimize Pi boot time ([22ba99b](https://github.com/balazsbencs/ardor/commit/22ba99b160a9c7dbd1bb07f65f6fdbb843b65ee1))
* **boot:** run splash after udev, disable unused BT, and update device IP ([450c9e0](https://github.com/balazsbencs/ardor/commit/450c9e00a49924af841f49cc8ad7f98f2b4489d6))
* **boot:** switch data partition from data=journal to data=ordered,commit=60 ([e7a188d](https://github.com/balazsbencs/ardor/commit/e7a188d9697459bb6f4e4e118aa5ed25cb9ca657))
* **ci:** cache Buildroot base image and optimize Pi firmware build ([56ff117](https://github.com/balazsbencs/ardor/commit/56ff117ea544620b8aca1ed9c5efc61025c2a64a))
* **nam:** integrate NeuralAmpModelerCore v0.7.0 with AArch64 NEON optimizations ([4a942ca](https://github.com/balazsbencs/ardor/commit/4a942ca7a6cfd6368d66343c361981c85377b75f))

## [0.1.146](https://github.com/balazsbencs/ardor/compare/v0.1.145...v0.1.146) (2026-12-21)

### Bug Fixes

* **control:** detect ADS1115 expression ADC under ti-ads1015 IIO name ([05ffa96](https://github.com/balazsbencs/ardor/commit/05ffa968609279ea7df7a140348f2a726afa8c26))

## [0.1.145](https://github.com/balazsbencs/ardor/compare/v0.1.144...v0.1.145) (2026-12-18)

### Bug Fixes

* **ui:** restore MIDI learn cancel button and OTA update overlay ([bcc49be](https://github.com/balazsbencs/ardor/commit/bcc49be1694f94459145d8467c7b9b1cc624d53d))

## [0.1.144](https://github.com/balazsbencs/ardor/compare/v0.1.141...v0.1.144) (2026-12-14)

### Features

* **nam:** fix gain calibration safety and add per-block NAM input/output gain and output modes ([58ceb20](https://github.com/balazsbencs/ardor/commit/58ceb2052bed0c1a9ea71b5018b7002dce47c8c5))
* **nam:** integrate NeuralAmpModeler-rs backend for Raspberry Pi 4 ([#172](https://github.com/balazsbencs/ardor/issues/172)) ([0c38d37](https://github.com/balazsbencs/ardor/commit/0c38d37dc42bc7abdd0433e7b4899d4eebfc0c44))
* **website:** bring Headliner to the homepage, docs, and interactive manual ([d64d681](https://github.com/balazsbencs/ardor/commit/d64d68117ddcae774676582823f6fc541caa19e5))

### Bug Fixes

* **dsp:** isolate FFT scratch, migrate trial builds and stream binary traces to stdout ([da1407d](https://github.com/balazsbencs/ardor/commit/da1407df82f0c153075397af3c10882a9dc59af6))
* load preset fixtures directly, support CMake 3.20 and orient vents and lid counterbores ([157622a](https://github.com/balazsbencs/ardor/commit/157622af1d6d9d6a1645dea4bcc87409bf936d74))
* **nam:** address PR review findings for calibration, A2 dual-tier modes, assignment gates, and soft limiter ([d8f5411](https://github.com/balazsbencs/ardor/commit/d8f5411917c1b5fbe5e6dcfa4da547149022ec2c))
* **pedal:** gate relay unmute, move runtime IPC to tmpfs, cache idle scene gain, and async preset prep ([24694cd](https://github.com/balazsbencs/ardor/commit/24694cd826d44c49ab962962e4459af00b6622a5))

## [0.1.141](https://github.com/balazsbencs/ardor/compare/v0.1.140...v0.1.141) (2026-12-10)

## [0.1.140](https://github.com/balazsbencs/ardor/compare/v0.1.137...v0.1.140) (2026-12-10)

## [0.1.137](https://github.com/balazsbencs/ardor/compare/v0.1.136...v0.1.137) (2026-12-10)

### Performance Improvements

* **dsp:** optimize convolution reverb, delay interpolation, and reverb hot paths ([1d2a20b](https://github.com/balazsbencs/ardor/commit/1d2a20b415d917e1cbc2adad5325dad87269fa92))

## [0.1.136](https://github.com/balazsbencs/ardor/compare/v0.1.133...v0.1.136) (2026-12-08)

### Features

* organize NAM capture packs and pedal favorites ([d9f1243](https://github.com/balazsbencs/ardor/commit/d9f124383f05d762b70c9188f282911d32d74e0c))

### Bug Fixes

* address NAM library review findings ([38b56cb](https://github.com/balazsbencs/ardor/commit/38b56cba187198928e17971e10ab613842758d2c))
* improve NAM picker legibility and keyboard navigation ([19883de](https://github.com/balazsbencs/ardor/commit/19883deca2ce96504ba4b8589b90f284398bf96e))
* **pedal:** enable undo after a NAM audition ([a324252](https://github.com/balazsbencs/ardor/commit/a324252e5f477796a5b25819e8f90a924c554438))

## [0.1.133](https://github.com/balazsbencs/ardor/compare/v0.1.132...v0.1.133) (2026-12-08)

### Features

* **manager:** show a blocking OTA update overlay ([d3dd7ba](https://github.com/balazsbencs/ardor/commit/d3dd7bac09e9835827e01983ecfa2637cfc2fb79))

## [0.1.132](https://github.com/balazsbencs/ardor/compare/v0.1.130...v0.1.132) (2026-12-07)

### Bug Fixes

* **manager:** allow TONE3000 cover images ([8e3e28a](https://github.com/balazsbencs/ardor/commit/8e3e28a9c6bf0efca0addd96e3fc284db6bbcde2))

## [0.1.130](https://github.com/balazsbencs/ardor/compare/v0.1.129...v0.1.130) (2026-11-30)

## [0.1.129](https://github.com/balazsbencs/ardor/compare/v0.1.127...v0.1.129) (2026-11-27)

### Bug Fixes

* **nam:** address flat HyperWaveNet compatibility review ([6b33eb2](https://github.com/balazsbencs/ardor/commit/6b33eb29062f52334ffcc260b260e444afca1e4f))
* preserve concurrent preset edits and completed recalls ([3c08adf](https://github.com/balazsbencs/ardor/commit/3c08adf9d941f8f3dd063323577338ad36aa3a12))
* restrict preset lock files to their owner ([648e446](https://github.com/balazsbencs/ardor/commit/648e4464788fa2e24c1f16d63643e79efeac3e9e))
* **scenes:** address the full scene audit ([01e4531](https://github.com/balazsbencs/ardor/commit/01e45312502c1f3c1bebcd6051b8e0a55c0e4f44))
* **scenes:** reconcile block edits and restore LAN recall ([786b40a](https://github.com/balazsbencs/ardor/commit/786b40af7b307bf21bf72354f8e1dae5724bdcc9))

## [0.1.127](https://github.com/balazsbencs/ardor/compare/v0.1.124...v0.1.127) (2026-11-26)

### Features

* add Mono Sum join for Dual Rig ([86dd20d](https://github.com/balazsbencs/ardor/commit/86dd20d793d2f9cb54f748b46459f7d12f038955))
* compact and relabel the expression module PCB ([d653bb6](https://github.com/balazsbencs/ardor/commit/d653bb6fea455ed69e62bdb12d7a9d7547d6a044))
* compact and relabel the MIDI input PCB ([1a9b63a](https://github.com/balazsbencs/ardor/commit/1a9b63a43f893a14e022cf7680419a2b6e070d82))
* **scripts:** add jack-to-jack latency measurement tool ([c6accdb](https://github.com/balazsbencs/ardor/commit/c6accdbbdae59cc95005120500c284a4dca029cc))

### Bug Fixes

* preserve existing latency captures ([ed57da2](https://github.com/balazsbencs/ardor/commit/ed57da2d6c83ed8d9fef9c711bde21c87fe25213))
* prevent ambiguous latency click matching ([9b3c239](https://github.com/balazsbencs/ardor/commit/9b3c239d85a250553459d1c51af7401c1fe8ba1d))
* record the KiCad DRC version for each board ([887d4c2](https://github.com/balazsbencs/ardor/commit/887d4c280c15a8f10a489b0390ee9237ba4a50b8))

## [0.1.124](https://github.com/balazsbencs/ardor/compare/v0.1.122...v0.1.124) (2026-11-26)

### Bug Fixes

* **tuner:** detect low bass strings ([5164827](https://github.com/balazsbencs/ardor/commit/516482772863f53d380363c43eb44c3ef59025b2))

## [0.1.122](https://github.com/balazsbencs/ardor/compare/v0.1.121...v0.1.122) (2026-11-23)

## [0.1.121](https://github.com/balazsbencs/ardor/compare/v0.1.120...v0.1.121) (2026-11-23)

## [0.1.120](https://github.com/balazsbencs/ardor/compare/v0.1.119...v0.1.120) (2026-11-16)

## [0.1.119](https://github.com/balazsbencs/ardor/compare/v0.1.116...v0.1.119) (2026-11-16)

## [0.1.116](https://github.com/balazsbencs/ardor/compare/v0.1.115...v0.1.116) (2026-11-09)

## [0.1.115](https://github.com/balazsbencs/ardor/compare/v0.1.114...v0.1.115) (2026-11-05)

### Features

* support HyperWaveNet models and full model playback on Pi 4 ([4565cbb](https://github.com/balazsbencs/ardor/commit/4565cbb46578ebbf4ec2daab41f6becd0d0f4564))

## [0.1.114](https://github.com/balazsbencs/ardor/compare/v0.1.113...v0.1.114) (2026-11-02)

## [0.1.113](https://github.com/balazsbencs/ardor/compare/v0.1.102...v0.1.113) (2026-11-02)

### Features

* **hardware:** add through-hole hand-assembly module variants ([c601014](https://github.com/balazsbencs/ardor/commit/c601014eb878db7f9db2b8f8120e9f9c2c9df646))
* **hardware:** compact layouts and adopt Hestore module packages ([70b0b52](https://github.com/balazsbencs/ardor/commit/70b0b52ec88ae81dfbc7923a478add68947b43fe))
* **hardware:** use hand-solderable OPA1656 headphone amplifier ([679b059](https://github.com/balazsbencs/ardor/commit/679b059e2cd614fb79e7a6d9c059548533ca004a))
* support for parametric a2 models ([a1ea3c4](https://github.com/balazsbencs/ardor/commit/a1ea3c41e417727449477e327e57ba03c14c0b98))

### Bug Fixes

* **hardware:** use Hestore TVS diodes in hand-assembly modules ([a1e4d17](https://github.com/balazsbencs/ardor/commit/a1e4d17e667b9e17844d0fca69a0a200c97d884d))
* **ota:** preserve signed requests and keep the touchscreen responsive ([5ce553a](https://github.com/balazsbencs/ardor/commit/5ce553ae1f1bc1c3b9e0c0b2b279d058fe0a06f4))

## [0.1.102](https://github.com/balazsbencs/ardor/compare/v0.1.101...v0.1.102) (2026-10-19)

## [0.1.101](https://github.com/balazsbencs/ardor/compare/v0.1.97...v0.1.101) (2026-10-19)

### Features

* **pedal:** use FS2 and FS4 for bank navigation ([101f52b](https://github.com/balazsbencs/ardor/commit/101f52bacb7929aafb3ba61d716ffad323943168))
* **pog3:** add filter and per-voice space stages ([9850875](https://github.com/balazsbencs/ardor/commit/9850875239a2b4161063bbdd860d5c9781e42463))
* **pog3:** add independent spectral attack and dry routing ([fa91f87](https://github.com/balazsbencs/ardor/commit/fa91f875e020494e3fc0b3fc0ee9c9d1c1af882c))
* **pog3:** add prepared expression controller and routing ([d0e7b0a](https://github.com/balazsbencs/ardor/commit/d0e7b0a46084ef50e81805ef85258327b9f48ed7))
* **pog3:** add spectral freeze and moving-carrier gliss ([a982411](https://github.com/balazsbencs/ardor/commit/a982411922461720ae8de73539b1323c3836e71d))
* **pog3:** add spectral octave bank and implementation plan ([dc703e3](https://github.com/balazsbencs/ardor/commit/dc703e3aab886008f7b57ad399885321e1ef343c))
* **pog3:** defer freeze and benchmark the reduced core ([efcfaf9](https://github.com/balazsbencs/ardor/commit/efcfaf9a1a6d978851208ab7ac837640b36ba497))
* **pog3:** integrate the prepared octave worker into the pedal app ([3f0e701](https://github.com/balazsbencs/ardor/commit/3f0e701ff335aa30f54aa82423ac243dfcd17d0a))
* **pog3:** validate fixed-delay CPU worker pipeline on pedal ([3d79b2c](https://github.com/balazsbencs/ardor/commit/3d79b2c32fc425183e658859788f0ddc51d7669c))

### Bug Fixes

* include worker underflows in device audio health checks ([31bc161](https://github.com/balazsbencs/ardor/commit/31bc1614ce9d4b13706e39407be6c34073d54d93))
* **pitch:** normalize rounded negative ring positions before reading ([6683879](https://github.com/balazsbencs/ardor/commit/6683879cc42909b57893b5a945870381f1e9e949))
* **pog3:** correct CodeQL metrics and refresh audited dependency ([121b8f4](https://github.com/balazsbencs/ardor/commit/121b8f4ee4b6ba999eaab3b885d335e48fb44864))
* **pog3:** match the Windows plugin static runtime in FFTW ([377c888](https://github.com/balazsbencs/ardor/commit/377c888c36805421bea6aa00227d2923c56b914f))
* **pog3:** recover one late worker and keep the serial chain audible ([6e6582f](https://github.com/balazsbencs/ardor/commit/6e6582f28dd97164cd919b029451d5628f9c0e8d))
* **pog3:** unmute codec output for live audition ([16ef4bb](https://github.com/balazsbencs/ardor/commit/16ef4bbb15cdd479f1b0d787b17baedb139a8aa4))
* **pog3:** validate supported controls and supply FFTW to desktop CI ([91fac42](https://github.com/balazsbencs/ardor/commit/91fac425766f80a0ee9c6539f66cd6c43761e28f))
* retain zero bank and slot in runtime apply commands ([d2043e6](https://github.com/balazsbencs/ardor/commit/d2043e60a8aef0f2443ca43209d9365ecb542741))

### Performance Improvements

* **pog3:** avoid round calls in bounded Attack matching ([8524286](https://github.com/balazsbencs/ardor/commit/852428609e2089e042d5d7c5762721fdbdc3415f))
* **pog3:** batch four live spectral source bins ([b4048ac](https://github.com/balazsbencs/ardor/commit/b4048ac9cb3f2c511ff6dc3e84a35fe6f8e86fa0))
* **pog3:** compact prepared storage without changing audio ([621729a](https://github.com/balazsbencs/ardor/commit/621729a086e8593ca8a0b3e70d8d3657e0c28905))
* **pog3:** evaluate pair batching and retain four-source traversal ([8ef7365](https://github.com/balazsbencs/ardor/commit/8ef73658de47389b2efe5f02d4b250750ed46dc4))
* **pog3:** measure and reject deferred Attack gain evaluation ([022be9a](https://github.com/balazsbencs/ardor/commit/022be9aeb1fff4a707e4f20458cdcbb24a854eb0))
* **pog3:** measure hybrid leftovers and prioritize callback peaks ([ed937f0](https://github.com/balazsbencs/ardor/commit/ed937f012d4c60cf91a5469dd4bfe17be9c8562d))
* **pog3:** partition exact top peaks with matched Pi evidence ([b892e7e](https://github.com/balazsbencs/ardor/commit/b892e7e0bb638bdb95162d2a097dca9bc0828165))
* **pog3:** prepare compact swaps and contiguous FFT stages ([4f5d572](https://github.com/balazsbencs/ardor/commit/4f5d572b8ee0072099e255bdd4893422fcb30dcb))
* **pog3:** prune partial searches and vectorize interior taps ([3fdb0fd](https://github.com/balazsbencs/ardor/commit/3fdb0fd7fc439d72e46bc484eb507bf0de98d6c4))
* **pog3:** reduce frame magnitude cost on Pi 4 ([88264d8](https://github.com/balazsbencs/ardor/commit/88264d8a775c88000fa26d93071961830f44d5ba))
* **pog3:** reduce phase and held rendering work ([12c927c](https://github.com/balazsbencs/ardor/commit/12c927c4cb61a163a7b2195350bc89c2cc6be5d4))
* **pog3:** reuse compact Attack birth-slot ordering ([010b370](https://github.com/balazsbencs/ardor/commit/010b3707a491272a1735998fb8c5414af9c634eb))
* **pog3:** skip bin sorting without peak overflow ([40b42c3](https://github.com/balazsbencs/ardor/commit/40b42c38016fbc2273b49afebaab89ea456bb8a1))
* **pog3:** skip silent held lobes after phase advancement ([3075078](https://github.com/balazsbencs/ardor/commit/3075078dd64053ffec0fc2f2c1bdb3d266bd40be))
* **pog3:** snapshot frame birth slots with matched Pi evidence ([5e32560](https://github.com/balazsbencs/ardor/commit/5e32560cbfce4d2b4afa9455029bc2bef11ec973))
* **pog3:** stage stereo analysis and balance weighted frame jobs ([5ea936e](https://github.com/balazsbencs/ardor/commit/5ea936e31cf2decb36620f604be29deeb6b9a7ba))
* **pog3:** transpose Hann lobes and retain Pi comparison ([709c502](https://github.com/balazsbencs/ardor/commit/709c5025296d88f3208cc77411718e119e123216))
* **pog3:** use prepared single-precision FFTW plans ([a16bf91](https://github.com/balazsbencs/ardor/commit/a16bf91a13f7726ef92061dedb7ffeca9a1c60cb))
* **pog3:** use real FFTs and packed synthesis on Pi 4 ([8a31cc6](https://github.com/balazsbencs/ardor/commit/8a31cc61d55322905fa53ff7476d83395359cc27))

## [0.1.97](https://github.com/balazsbencs/ardor/compare/v0.1.95...v0.1.97) (2026-10-12)

## [0.1.95](https://github.com/balazsbencs/ardor/compare/v0.1.94...v0.1.95) (2026-10-12)

## [0.1.94](https://github.com/balazsbencs/ardor/compare/v0.1.90...v0.1.94) (2026-10-12)

### Bug Fixes

* enlarge Bank label and show buffer telemetry while editing ([eebaeb6](https://github.com/balazsbencs/ardor/commit/eebaeb6f6973ec36f73d1ee876e367a77825f400))
* preserve Tone3000 integration and silence preset switch toast ([cee8b2a](https://github.com/balazsbencs/ardor/commit/cee8b2a627f43081722e48757908146e318d035b))

## [0.1.90](https://github.com/balazsbencs/ardor/compare/v0.1.89...v0.1.90) (2026-10-09)

### Features

* add standalone desktop app and downloadable Mac beta builds and CLAP module ([#111](https://github.com/balazsbencs/ardor/issues/111)) ([44e3077](https://github.com/balazsbencs/ardor/commit/44e30779d0c68a9d7e624bec263b464fc99b67a8))

## [0.1.89](https://github.com/balazsbencs/ardor/compare/v0.1.87...v0.1.89) (2026-10-05)

## [0.1.87](https://github.com/balazsbencs/ardor/compare/v0.1.85...v0.1.87) (2026-10-03)

### Features

* add budget Rev C IO and independent function modules ([#101](https://github.com/balazsbencs/ardor/issues/101)) ([f32ac8b](https://github.com/balazsbencs/ardor/commit/f32ac8b6f07449225f8ee353416cb1f66aa5cab7)), closes [#108](https://github.com/balazsbencs/ardor/issues/108), references [#105](https://github.com/balazsbencs/ardor/issues/105) [#106](https://github.com/balazsbencs/ardor/issues/106)
* finalize Ardor IO hardware rev2 production package ([#100](https://github.com/balazsbencs/ardor/issues/100)) ([c324e4a](https://github.com/balazsbencs/ardor/commit/c324e4a4f4f8575ac8f0c76e82775c470e6869b5))

## [0.1.85](https://github.com/balazsbencs/ardor/compare/v0.1.84...v0.1.85) (2026-10-02)

### Bug Fixes

* enable pull-ups for rotary encoder inputs ([0ffce22](https://github.com/balazsbencs/ardor/commit/0ffce225957e7323e76d9de8d3619a89de73dd42))

## [0.1.84](https://github.com/balazsbencs/ardor/compare/v0.1.83...v0.1.84) (2026-10-02)

### Features

* **reverb:** add IR reverb time control with live decay crossfade ([30cf974](https://github.com/balazsbencs/ardor/commit/30cf9742395901e483831f8ce1e9728bc9f34764))

## [0.1.83](https://github.com/balazsbencs/ardor/compare/v0.1.82...v0.1.83) (2026-10-02)

### Features

* **phaser:** add circuit-informed PH-2 Mode 1 and Mode 2 ([ccc0f86](https://github.com/balazsbencs/ardor/commit/ccc0f869ef85f9ac254e4b524d8762e8d80882e6))

## [0.1.82](https://github.com/balazsbencs/ardor/compare/v0.1.79...v0.1.82) (2026-09-28)

### Bug Fixes

* **delay:** fade capped let-ring tails over final repeat ([#97](https://github.com/balazsbencs/ardor/issues/97)) ([dc4f371](https://github.com/balazsbencs/ardor/commit/dc4f3711ba5d47aa4ce83f60ee802c6d9d814104)), references [#99](https://github.com/balazsbencs/ardor/issues/99)
* **delay:** stabilize feedback and smooth delay automation ([#96](https://github.com/balazsbencs/ardor/issues/96)) ([c3ff4ec](https://github.com/balazsbencs/ardor/commit/c3ff4ecc4381b95720474c1f9f243acdf6ccfc42))
* **reverb:** stabilize feedback and smooth live controls ([#95](https://github.com/balazsbencs/ardor/issues/95)) ([c8426cf](https://github.com/balazsbencs/ardor/commit/c8426cfc1b50dd6d07633e3370a9b28cc13f82ed))

## [0.1.79](https://github.com/balazsbencs/ardor/compare/v0.1.78...v0.1.79) (2026-09-28)

## [0.1.78](https://github.com/balazsbencs/ardor/compare/v0.1.77...v0.1.78) (2026-09-26)

### ⚠ BREAKING CHANGES

* the modulation-slot Filter's Tone now sets only the
  frequency (80 Hz-12 kHz, log scale) and a new Type control selects
  LP / BP / HP / Notch. A saved Filter without Type loads as low-pass at the
  frequency its Tone value now maps to; before, Tone also picked the type.
  Re-select Type for band-pass, high-pass or notch settings.

### Features

* **harmonizer:** faster note tracking, a second voice and stereo input ([b2437d4](https://github.com/balazsbencs/ardor/commit/b2437d4ce1558f23c328b42e87e4705351d060c6))
* **mod:** physical models for Vibe, opto trem, Rotary motor and Chorus ensemble ([581fe78](https://github.com/balazsbencs/ardor/commit/581fe7896ad3a3ea2355db02094634b485e4e6d3))
* **mod:** stereo input, level-true mix and extra controls ([ac60f6b](https://github.com/balazsbencs/ardor/commit/ac60f6b5fba5a86ab8a6922bfa9f16934ea19ce4))

### Bug Fixes

* **audio:** resample convolution reverb IRs to engine rate ([2f45eba](https://github.com/balazsbencs/ardor/commit/2f45eba352f659451b656efd68d708d8db7f377f))
* **catalog:** make the Lo-fi grit display independent of FMA ([df4a554](https://github.com/balazsbencs/ardor/commit/df4a554e47b592bd838d16bcc5270f1696b675b2))
* **chorus:** let Mix work in the Vibrato type ([3889049](https://github.com/balazsbencs/ardor/commit/38890491cb2771c1e03d5cf3f39228c9f844272b)), references [#87](https://github.com/balazsbencs/ardor/issues/87)
* **delay:** unity dry, stable Grit, clean Filter/Tape/BBD, level-true Tone, Width ([2398dcf](https://github.com/balazsbencs/ardor/commit/2398dcf2145795253f1fcb5e0ff84b06640fd531))
* **harmonizer:** keep Voice 1 centred while Voice 2 is silent ([703dbff](https://github.com/balazsbencs/ardor/commit/703dbff893ad59e64a919a4581802989779caa1c)), references [#89](https://github.com/balazsbencs/ardor/issues/89)
* **mod:** correct measured defects in the classic modulation effects ([24936fa](https://github.com/balazsbencs/ardor/commit/24936fae938504451eab70a75725b046b6149bef))
* **mod:** working frequency shifter, independent filter type, stable ladder, level-true formant ([38a2bbf](https://github.com/balazsbencs/ardor/commit/38a2bbfa4e1510873132ed18ac9ce96d87ce79f2))
* **pitch:** in-tune Whammy with Detune, balanced Poly Octave, steady Harmonizer ([fe977be](https://github.com/balazsbencs/ardor/commit/fe977bec22a6294000483a870264f54a297c4510))
* **whammy:** tune the right Detune voice's anti-alias filter for its real pitch ([5ba832b](https://github.com/balazsbencs/ardor/commit/5ba832b685f5dd1ac0a5f4d5f055b1bca089a803)), references [#88](https://github.com/balazsbencs/ardor/issues/88)

### Documentation

* add release notes for changes to saved settings ([b0bc24f](https://github.com/balazsbencs/ardor/commit/b0bc24f41d7ad908a0171aa7d78886b9af2611d0)), references [#91](https://github.com/balazsbencs/ardor/issues/91)

## [0.1.77](https://github.com/balazsbencs/ardor/compare/v0.1.74...v0.1.77) (2026-09-25)

### Features

* **website:** adopt the Lamp Black palette, type, and chrome ([0630128](https://github.com/balazsbencs/ardor/commit/06301284a572e4e4bdef564def868cf0b3cacd08))
* **website:** rebuild the homepage in the Lamp Black direction ([fa5584f](https://github.com/balazsbencs/ardor/commit/fa5584f28996278d2d56a9e62b5d1f44b37bbd6d))
* **website:** restyle the docs and use real screens in the guides ([b65a87e](https://github.com/balazsbencs/ardor/commit/b65a87e6eef90b51d6f9096ae2387df7d6685360))
* **website:** show the Lamp Black screen in the interactive manual ([0037db5](https://github.com/balazsbencs/ardor/commit/0037db5e005bbd78f7f66170dfb56d97b6dbe9c6))

### Bug Fixes

* **pedal:** open choice pickers from nested buttons ([997a446](https://github.com/balazsbencs/ardor/commit/997a446a99d28f4ec2c5ff31168c6989e80f31b1))
* **website:** add Node type definitions for the demo audio loader ([7936c9d](https://github.com/balazsbencs/ardor/commit/7936c9d4d04711f231786eb1aa743035e940cd2b))
* **website:** show every catalog block and take counts from the catalog ([fd85bb7](https://github.com/balazsbencs/ardor/commit/fd85bb757aa4292bb488ded4abc31880708ec443))

## [0.1.74](https://github.com/balazsbencs/ardor/compare/v0.1.72...v0.1.74) (2026-09-25)

### Bug Fixes

* **pedal:** restore footswitch and looper control ([#80](https://github.com/balazsbencs/ardor/issues/80)) ([e411512](https://github.com/balazsbencs/ardor/commit/e4115127fc82fc68bfa49bfddbbd3768e61f58e0)), references [#81](https://github.com/balazsbencs/ardor/issues/81)

## [0.1.72](https://github.com/balazsbencs/ardor/compare/v0.1.71...v0.1.72) (2026-09-25)

### Bug Fixes

* **manager:** contain signal chain block actions ([#83](https://github.com/balazsbencs/ardor/issues/83)) ([e7b03ee](https://github.com/balazsbencs/ardor/commit/e7b03ee40211213f31ca08a23c95320d90d036bd))

## [0.1.71](https://github.com/balazsbencs/ardor/compare/v0.1.70...v0.1.71) (2026-09-25)

### Features

* Lamp Black touchscreen UI ([#79](https://github.com/balazsbencs/ardor/issues/79)) ([4998e8d](https://github.com/balazsbencs/ardor/commit/4998e8dba5ff8b63e344c02dea684dc54eeda658))

## [0.1.70](https://github.com/balazsbencs/ardor/compare/v0.1.69...v0.1.70) (2026-09-23)

## [0.1.69](https://github.com/balazsbencs/ardor/compare/v0.1.68...v0.1.69) (2026-09-23)

## [0.1.68](https://github.com/balazsbencs/ardor/compare/v0.1.67...v0.1.68) (2026-09-22)

## [0.1.67](https://github.com/balazsbencs/ardor/compare/v0.1.66...v0.1.67) (2026-09-22)

## [0.1.66](https://github.com/balazsbencs/ardor/compare/v0.1.65...v0.1.66) (2026-09-18)

## [0.1.65](https://github.com/balazsbencs/ardor/compare/v0.1.61...v0.1.65) (2026-09-14)

## [0.1.61](https://github.com/balazsbencs/ardor/compare/v0.1.60...v0.1.61) (2026-09-14)

## [0.1.60](https://github.com/balazsbencs/ardor/compare/v0.1.55...v0.1.60) (2026-09-09)

## [0.1.55](https://github.com/balazsbencs/ardor/compare/v0.1.54...v0.1.55) (2026-09-09)

## [0.1.54](https://github.com/balazsbencs/ardor/compare/v0.1.53...v0.1.54) (2026-09-04)

### Features

* add pedal backup and restore ([#59](https://github.com/balazsbencs/ardor/issues/59)) ([82bcdd3](https://github.com/balazsbencs/ardor/commit/82bcdd361f2e4398559db477cc6fc3fccbd52b2d))

## [0.1.53](https://github.com/balazsbencs/ardor/compare/v0.1.52...v0.1.53) (2026-09-03)

### Features

* add pedal backup and restore ([4d4fccf](https://github.com/balazsbencs/ardor/commit/4d4fccfc314162f7c62b50e74b1109761cc67115))

### Bug Fixes

* **ui:** make cloud claim notices dismissible banners ([c244a23](https://github.com/balazsbencs/ardor/commit/c244a237c4b17120e49eb2d9dafb15a227cc00ed))

## [0.1.52](https://github.com/balazsbencs/ardor/compare/v0.1.51...v0.1.52) (2026-09-03)

## [0.1.51](https://github.com/balazsbencs/ardor/compare/v0.1.50...v0.1.51) (2026-09-02)

### Features

* add Ladder Sweep effect and boot splash ([#56](https://github.com/balazsbencs/ardor/issues/56)) ([2cbaef1](https://github.com/balazsbencs/ardor/commit/2cbaef154bb1529b31e970611838cd1d7caadbcf))

## [0.1.50](https://github.com/balazsbencs/ardor/compare/v0.1.49...v0.1.50) (2026-09-02)

### Features

* **boot:** add Ardor framebuffer splash screen ([#55](https://github.com/balazsbencs/ardor/issues/55)) ([a1e770c](https://github.com/balazsbencs/ardor/commit/a1e770c5f6a6ff3058a7eb1a0d279f04e9869cc2))

## [0.1.49](https://github.com/balazsbencs/ardor/compare/v0.1.46...v0.1.49) (2026-09-01)

### Features

* **control-io:** add galvanically isolated MIDI input ([6c8a960](https://github.com/balazsbencs/ardor/commit/6c8a960c1a108f9f3f4a853b63fbbeffc3866ae1))
* **looper:** add four-track performance looper ([cc87713](https://github.com/balazsbencs/ardor/commit/cc87713e94991c20e779686c1eee0c87c625304a))

### Bug Fixes

* **manager:** update vulnerable browserslist dependency ([f646ef1](https://github.com/balazsbencs/ardor/commit/f646ef10710e920fe8045545f61afa919bba3f84))
* **ui:** refine master control and full-height block drawer ([d7651f8](https://github.com/balazsbencs/ardor/commit/d7651f8efba859f9baab98946b42f8cea85c8c8b))

## [0.1.46](https://github.com/balazsbencs/ardor/compare/v0.1.39...v0.1.46) (2026-08-31)

### Features

* add control I/O board and fail-safe audio relay control ([#45](https://github.com/balazsbencs/ardor/issues/45)) ([99bbadc](https://github.com/balazsbencs/ardor/commit/99bbadcdaa2e9e4cb3d79be5bd8ed497552eef11))
* **website:** refresh website and hardware documentation ([#49](https://github.com/balazsbencs/ardor/issues/49)) ([319e6e0](https://github.com/balazsbencs/ardor/commit/319e6e0bca7847ae9cf3edd82a647673233caea6))

### Bug Fixes

* **tape:** make tone controls responsive ([#43](https://github.com/balazsbencs/ardor/issues/43)) ([91dc3af](https://github.com/balazsbencs/ardor/commit/91dc3af9d33d96a326b9196a672f7213241cf1e8))

## [0.1.39](https://github.com/balazsbencs/ardor/compare/v0.1.38...v0.1.39) (2026-08-21)

### Features

* **tone3000:** enable local device model browsing ([#44](https://github.com/balazsbencs/ardor/issues/44)) ([2e2b5d6](https://github.com/balazsbencs/ardor/commit/2e2b5d6aaa6feb6d55f1c3d4a8ef87573a42799e))

## [0.1.38](https://github.com/balazsbencs/ardor/compare/v0.1.24...v0.1.38) (2026-08-21)

### Features

* add NAM benchmarking and latency tools ([d31b2e0](https://github.com/balazsbencs/ardor/commit/d31b2e09f21f18f0299e98d73c330740f94c03db))
* add NAM benchmarking and latency tools ([392c13c](https://github.com/balazsbencs/ardor/commit/392c13c638a281f1340a1e0dafb35dd521ef9810))
* **eq:** add high-pass and low-pass filters ([462a93d](https://github.com/balazsbencs/ardor/commit/462a93db0670aacc184ca84bf7de5b8188fb7b0a))
* **eq:** add high-pass and low-pass filters ([9c7af31](https://github.com/balazsbencs/ardor/commit/9c7af316923d375fdd2a8f3857f7bd652f7339f8))
* **eq:** add selectable pass-filter slopes ([dbfed93](https://github.com/balazsbencs/ardor/commit/dbfed935fd6c56c402eb3fc41efe8470c4a3cab4))
* **eq:** add selectable pass-filter slopes ([cfc7bf2](https://github.com/balazsbencs/ardor/commit/cfc7bf2e2338498009ba19f7958c6ac17866b7ce))
* ota upgrades with github releases ([4c30392](https://github.com/balazsbencs/ardor/commit/4c3039288453e3371470fab66192d24e282ebe1d))
* ota upgrades with github releases ([0dba758](https://github.com/balazsbencs/ardor/commit/0dba7580f4ed87932ae5cc2fa070ca0ed18cd955))
* preset title renaming ([9925eb3](https://github.com/balazsbencs/ardor/commit/9925eb3914913392553463482780b186e00a7aef))
* promote stacked tape and desktop changes ([#34](https://github.com/balazsbencs/ardor/issues/34)) ([126405a](https://github.com/balazsbencs/ardor/commit/126405a30d125500132737c070a6e959f9535829)), references [#28](https://github.com/balazsbencs/ardor/issues/28) [#29](https://github.com/balazsbencs/ardor/issues/29)
* release stacked UI and firmware updates ([#41](https://github.com/balazsbencs/ardor/issues/41)) ([831e81b](https://github.com/balazsbencs/ardor/commit/831e81ba390a99118523d05254120e24b65f429e))
* **ui:** make block headers full-width drag surfaces ([6cb0463](https://github.com/balazsbencs/ardor/commit/6cb04635bbae5740945ba527a7939e475044e230))
* **ui:** make block headers full-width drag surfaces ([286284f](https://github.com/balazsbencs/ardor/commit/286284fe8d28ee3bad9f59ed0f7fe2130353daf6))
* **ui:** redesign preset cards for at-a-glance readability ([4872e71](https://github.com/balazsbencs/ardor/commit/4872e7146ff8210a6f9470d31bb4154c97198926))
* **ui:** redesign preset cards for at-a-glance readability ([a8de1af](https://github.com/balazsbencs/ardor/commit/a8de1af17328a09d353e9430e53a55d2f80f0ac3))
* **ui:** replace parameter sliders with rail controls ([e094b6b](https://github.com/balazsbencs/ardor/commit/e094b6be3bd29c2c09c1cc616c68ebecf83a5c1f))
* **wah:** add GCB-95 wah effect ([3ed7bc3](https://github.com/balazsbencs/ardor/commit/3ed7bc32d036511c7bbf88010faee9591395c7ec))
* whammy mode + dsp quality fixes ([fc7cefc](https://github.com/balazsbencs/ardor/commit/fc7cefc1314a1ba6505437dd0bee655166a5d0fe))

### Bug Fixes

* **buildroot:** refresh generated defconfig ([#33](https://github.com/balazsbencs/ardor/issues/33)) ([1fb8fc2](https://github.com/balazsbencs/ardor/commit/1fb8fc2f612d3095b9403e20bd2d966270b0c45e))
* codeql issue fix ([be19676](https://github.com/balazsbencs/ardor/commit/be1967678c1208856cfbcd374c7f12a91f107892))
* codeql issue fix ([a60b04e](https://github.com/balazsbencs/ardor/commit/a60b04eb13d676dca2e3fdc7c3e691c1b822f3b3))
* parameter window and test issues ([b2887ee](https://github.com/balazsbencs/ardor/commit/b2887eebde8b13e14bb7e1726ff2d102cd1a4e26))

## [0.1.24](https://github.com/balazsbencs/ardor/compare/v0.1.23...v0.1.24) (2026-08-13)

### Features

* add NAM benchmarking and latency tools ([939be18](https://github.com/balazsbencs/ardor/commit/939be18954327ae313c0bcd70a7298c7d16666c3))
* add NAM benchmarking and latency tools ([3337fae](https://github.com/balazsbencs/ardor/commit/3337fae86e056f2f9e0cf511c56cdd21c9b33306))

## [0.1.23](https://github.com/balazsbencs/ardor/compare/v0.1.20...v0.1.23) (2026-08-12)

### Features

* adding website first version ([1cea0b3](https://github.com/balazsbencs/ardor/commit/1cea0b3441fb3f227d6ae2123624f34fcd22c00c))
* **cloud:** add hosted accounts and device claiming ([38cbe1c](https://github.com/balazsbencs/ardor/commit/38cbe1c95714125e9460aa2b00314256eee76fea))
* **cloud:** relay hosted preset operations ([b1aee04](https://github.com/balazsbencs/ardor/commit/b1aee042655639ba043623982c31de1218b78ce8))
* **cloud:** stream hosted assets and tone3000 ([37d54fd](https://github.com/balazsbencs/ardor/commit/37d54fdf9f7d2b5f16c6da20d300967173961cac))
* **deploy:** update pedal and manager over LAN ([f5e6ac3](https://github.com/balazsbencs/ardor/commit/f5e6ac36c63635dee83f3b2ac88a0313f8426990))
* manager updates + audio latency setting ([d46a6d7](https://github.com/balazsbencs/ardor/commit/d46a6d7d477f66ba79899d39cbe2cc7f53563ce0))
* **managerd:** add cloud protocol foundation ([636737d](https://github.com/balazsbencs/ardor/commit/636737dd8985a3032e31cf2f1de00cab652f51dc))
* **managerd:** add local access and factory reset ([723bdeb](https://github.com/balazsbencs/ardor/commit/723bdeb31ecb7ff1db1155875d598027f9a17ba6))
* **manager:** serve device-hosted web UI ([4f3790d](https://github.com/balazsbencs/ardor/commit/4f3790da5d7ea8e9bdb7dc3f927ca533f486e54e))
* more redesign changes ([a9f51ae](https://github.com/balazsbencs/ardor/commit/a9f51ae6ba75dfd40f738847e56ff74e392df667))
* ui changes ([943e090](https://github.com/balazsbencs/ardor/commit/943e09023b461a2f513c299bd86538838a739344))
* **wah:** add GCB-95 netlist and audio-taper pot law ([4391975](https://github.com/balazsbencs/ardor/commit/4391975f4a7f4c9312b5d0a08fed07e0283ff65f))
* **wah:** derive DK state-space matrices from the netlist ([39336b8](https://github.com/balazsbencs/ardor/commit/39336b87756e60ff19617a79fad9132b5ea254cc))
* **wah:** evaluate the DK model from the precomputed table ([3e9aa3c](https://github.com/balazsbencs/ardor/commit/3e9aa3c97d7ff43d446a556ec6de2be90e17e983))
* **wah:** generate the nonlinear solution table offline ([085a058](https://github.com/balazsbencs/ardor/commit/085a05837759539140fd738d59a18203d7777e07))

### Bug Fixes

* wah algorithms ([8c691b2](https://github.com/balazsbencs/ardor/commit/8c691b2e3c38ed2cc97c793253a0ef0fbe288b92))
* **wah:** correct the netlist from the LTspice schematic ([77296b2](https://github.com/balazsbencs/ardor/commit/77296b2b42678d9fb3d6e9accdec3cdeae1ed1db))

## [0.1.20](https://github.com/balazsbencs/ardor/compare/v0.1.19...v0.1.20) (2026-08-03)

### Features

* midi learn and UI improvements ([676046b](https://github.com/balazsbencs/ardor/commit/676046b999638bcb564611c498082dd5a51f9229))

## [0.1.19](https://github.com/balazsbencs/ardor/compare/v0.1.18...v0.1.19) (2026-08-03)

### Features

* midi receieve and expression pedal input ([df35dae](https://github.com/balazsbencs/ardor/commit/df35dae4418fda149c8d2115476e7f16200fef39))

## [0.1.18](https://github.com/balazsbencs/ardor/compare/v0.1.17...v0.1.18) (2026-08-03)

## [0.1.16](https://github.com/balazsbencs/ardor/compare/v0.1.15...v0.1.16) (2026-07-31)

## [0.1.15](https://github.com/balazsbencs/ardor/compare/v0.1.14...v0.1.15) (2026-07-30)

### Features

* stereo effect chain ([#8](https://github.com/balazsbencs/ardor/issues/8)) ([3bb84e7](https://github.com/balazsbencs/ardor/commit/3bb84e7007c77047326225ab50b06ac047414ae3))

## [0.1.14](https://github.com/balazsbencs/ardor/compare/v0.1.13...v0.1.14) (2026-07-30)

### Features

* adding mini pcb buffer board kicad project with jlcpcb order files ([38d2043](https://github.com/balazsbencs/ardor/commit/38d204322e9830076bcf6727fb4f190628c14a65))

## [0.1.13](https://github.com/balazsbencs/ardor/compare/v0.1.12...v0.1.13) (2026-07-30)

### Bug Fixes

* 3d print screen cutout should not be centered ([aabf4ee](https://github.com/balazsbencs/ardor/commit/aabf4eeb67a42003022352b4371288070fd63109))

## [0.1.12](https://github.com/balazsbencs/ardor/compare/v0.1.10...v0.1.12) (2026-07-30)

### Features

* 3d printed enclosure in openscad ([46b02a9](https://github.com/balazsbencs/ardor/commit/46b02a9bbe15b0957a70933a365c1571ff03878b))

## [0.1.10](https://github.com/balazsbencs/ardor/compare/v0.1.9...v0.1.10) (2026-07-22)

## [0.1.9](https://github.com/balazsbencs/ardor/compare/v0.1.8...v0.1.9) (2026-07-22)

## [0.1.8](https://github.com/balazsbencs/ardor/compare/v0.1.7...v0.1.8) (2026-07-22)

## [0.1.7](https://github.com/balazsbencs/ardor/compare/v0.1.6...v0.1.7) (2026-07-22)

## [0.1.6](https://github.com/balazsbencs/ardor/compare/615f414dd9f48fe1af56c38e6d330fe9c041ad29...v0.1.6) (2026-07-22)

### Features

* live audio block edit changes ([a47671c](https://github.com/balazsbencs/ardor/commit/a47671cea25b5eb2e3dcda5c90c9ff9329222ae2))

### Bug Fixes

* **manager:** configure platform bundle icons ([615f414](https://github.com/balazsbencs/ardor/commit/615f414dd9f48fe1af56c38e6d330fe9c041ad29))
* tone3000 test issue ([e080b71](https://github.com/balazsbencs/ardor/commit/e080b71c7e542879872e069c814339f45233a9dc))
* tuner fix with github actions fix ([ea14db3](https://github.com/balazsbencs/ardor/commit/ea14db3ec9007fee3a05e76a7f552de9ff50022d))
