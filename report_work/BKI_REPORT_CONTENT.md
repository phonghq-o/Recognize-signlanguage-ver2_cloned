# 00 — Submission identity

## Official Grand Final form fields

| Form field | Competition submission |
|---|---|
| Team name | A.U.R.A. |
| Project name | Advanced Unit & Responsive Accessory — standalone bidirectional wearable communication assistant |
| Team leader | Hồ Đức Huy • Student ID 2511483 • hoduchuyhuy@gmail.com • 0563 067 585 |
| Mentor | Dr. Lê Trọng Nhân • Ho Chi Minh City University of Technology • trongnhanle@hcmut.edu.vn • 0906 362 340 |
| Research fields | Electricity and Electronics • Applied Sciences • Computer Science and Engineering |
| Category | BKI 2026 Grand Final — University Category |

> [!WARNING] Filing check
> Contact details were carried forward from the team’s Round 2 submission. Verify them before filing the official form.

## How this dossier maps to the form

| Official requirement | Where addressed |
|---|---|
| Summary, maximum 500 words | Section 01 |
| Detailed idea and innovation, minimum 300 words | Sections 02–07 |
| Prototype and real-world demonstration | Section 06 |
| Market feasibility and competitors | Sections 08–09 |
| Business model and three-year forecast | Section 10 |
| SWOT and development strategy | Sections 11–12 |
| Human resources | Section 13 |
| Social contribution and team aspirations | Sections 14–16 |

# 01 — Executive summary

> [!NOTE] Form-ready summary
> Approximately 476 words. It is designed to remain below the official 500-word limit.

A.U.R.A. is a phone-independent, cloud-assisted wearable communication terminal for Deaf, hard-of-hearing, non-speaking and speech-disabled users who can reliably perform a supported one-hand gesture vocabulary. Its purpose is practical: enable short face-to-face conversations when the other person does not know sign language. The wearer’s five flex sensors and wrist IMU feed an ESP32-S3 running a local TinyML model. Recognized words are stabilized, shown on the 368×448 AMOLED and spoken through the onboard audio path. In the reverse direction, the hearing conversation partner speaks into the device microphone. AURA sends a short audio sample over authenticated HTTPS to a FastAPI backend, which asks Gemini to produce a faithful transcript, short display text and only supported animation tokens. The device then shows the text and plays a local animation or falls back to text.

This architecture directly resolves the weakness of one-way sign-to-speech gloves: the hearing person does not need to know signs, and the wearer does not need to hear the reply. Core gesture-to-text and speech remains local and usable without cloud AI; cloud processing is reserved for speech interpretation and optional chatbot assistance. Provider keys never reside on the device, and device requests use HMAC-SHA256 authentication. The current firmware has dual OTA slots, an embedded 192 KB model and SD-card animation loading demonstrated at approximately 3 ms for a five-frame prototype asset.

AURA’s defensible advantage is not a claim of universal sign-language translation. One glove cannot capture two hands, facial grammar, body movement or spatial syntax. The initial product is therefore a configurable task-vocabulary communicator, expanded and validated with fluent signers. Compared with captioning-only apps, AURA adds an outgoing gesture channel. Compared with camera recognition, it avoids continuous camera framing and performs core gesture inference locally, while honestly supporting a narrower vocabulary. Compared with app-dependent smart gloves, AURA integrates display, microphone, speaker and processing on the wearable.

The startup enters through B2B2C pilots with special schools, vocational programs, disability-support organizations and inclusive employers. These buyers can fund multiple devices, coordinate fitting and training, and provide measurable evidence. The current one-off prototype BOM is VND 3.5205 million, dominated by VND 2.4 million of retail flex sensors. Production feasibility therefore depends on qualified bulk or custom sensing elements, design for manufacturing, paid pilot conversion and field reliability. An illustrative base case sells 150, 900 and 3,000 devices in Years 1–3, reaches annual operating break-even during Year 3, and requires approximately VND 2.5 billion of initial financing. Every commercial number is treated as a testable hypothesis.

BKI support would fund co-design with Deaf users, a validated regional VSL task vocabulary, balanced multi-user data, 20-device usability trials, supplier RFQs, production security and a paid institutional pilot. AURA’s ambition is not to replace sign language or human interpreters; it is to make routine communication faster, more independent and more dignified.

> [!DARK] One-line investment case
> AURA has built the two-way edge-cloud prototype and now needs evidence, accessibility co-design and production engineering to turn it into a credible institutional assistive-technology business.

# 02 — Problem and opportunity

## The judge’s critical question

> [!WARNING] If the wearer cannot hear the reply, what has the glove actually solved?
> A sign-to-speech glove solves only the wearer’s outgoing message. A complete assistive interaction must also return the other person’s reply in a visual form the wearer can understand.

AURA’s answer is one two-mode conversation interface. In **I Sign**, the wearer communicates outward through locally recognized gestures, text and speech. In **Listen**, the other person simply speaks; AURA returns readable text and, where validated content exists, a local sign-animation cue. Neither participant must already understand the other participant’s communication mode.

## Who experiences the problem

| Participant | Barrier in a routine interaction | AURA’s proposed role |
|---|---|---|
| Deaf signer | The partner may not understand signs; spoken replies may be inaccessible. | Gesture-to-text and speech outward; speech-to-text and visual output inward. |
| Non-speaking or speech-disabled user | Typing can be slow, socially disruptive or physically difficult. | A personalized gesture vocabulary triggers short, high-frequency messages. |
| Hearing conversation partner | May not know sign language or an accessibility app. | Speak normally and read or hear the wearer’s translated message. |
| School, employer or service point | Interpreter coverage is limited for spontaneous low-stakes interactions. | Dedicated routine-task support with human escalation for high-stakes cases. |

## Evidence of need without inflating the market

- WHO estimates that 430 million people require rehabilitation for disabling hearing loss, with an annual global cost of almost US$1 trillion from unaddressed hearing loss [1]. This is evidence of need, not AURA’s customer count.
- The World Federation of the Deaf estimates more than 70 million people belong to signing Deaf communities and emphasizes that sign languages are not universal [2].
- Viet Nam’s 2016–17 national survey identified approximately 6.2 million persons with disabilities and about 12 million households containing a person with disability [4]. The figure covers all disability categories and cannot be used as AURA’s TAM.
- The addressable customer is an intersection: compatible hand mobility, a supported vocabulary, preferred communication mode, training access, a willing payer and an acceptable wearable form factor.

> [!NOTE] Respectful terminology
> This report uses Deaf or deaf, hard of hearing, non-speaking and speech-disabled. It avoids “deaf-mute,” “deaf and dumb” and the assumption that hearing loss means inability to speak.

## The job to be done

The initial job is not “translate all sign language.” It is: **complete a short, frequent, low-stakes face-to-face task when the two people do not share a communication mode.** Examples include asking for help, confirming a work instruction, requesting more, saying stop, answering yes or no, thanking someone and understanding a short spoken reply.

This focus is commercially useful because it creates a measurable comparison against substitutes. AURA should be tested against phone typing, phone text-to-speech and live captions using the same tasks. If it is not faster, easier or preferred for at least one repeated situation, the product must be redesigned rather than defended through model accuracy alone.

# 03 — The product concept

> [!DARK] Value proposition
> The wearer signs; AURA speaks. The other person speaks; AURA shows the response.

## Product principles

| Principle | Design consequence | Startup benefit |
|---|---|---|
| Bidirectional by default | I Sign and Listen share one conversation surface. | Solves a complete job rather than demonstrating one model. |
| Edge-first | Gesture inference and outbound speech remain local. | Low latency, less gesture-data exposure and resilience without cloud. |
| Cloud where it adds value | Speech interpretation and optional AI run behind a provider-neutral backend. | Better capability without provider secrets on the wearable. |
| Honest vocabulary boundary | Only supported one-hand concepts are marketed; uncertainty permits correction and text fallback. | Reduces linguistic, safety and trust risk. |
| Upgradeable content | Firmware and model update atomically; compact animation packs can live on SD. | Controlled expansion without indefinitely growing the firmware image. |
| Institutions first | Calibration, onboarding, training, warranty and content governance are part of the offer. | Structured evidence and lower support cost per device. |

## Supported first-release use cases

- Short daily requests in schools and vocational centres: help, stop, more, yes or no, thank you, needs and simple task confirmations.
- Structured workplace exchanges where a validated 40–100 phrase vocabulary can be compared with typing.
- Family or caregiver communication using a shared user-specific gesture set.
- Public-service pilots with visible text and a clear path to manual help when a concept is unsupported.
- Optional low-risk AI chat after the core conversation product is stable.

## Explicit exclusions for v1

- Unrestricted ASL or VSL translation. A single glove does not capture two hands, facial grammar, torso motion or spatial reference.
- Medical, legal, emergency or formal educational interpretation without a qualified human fallback.
- External actions, purchases, messaging or account changes controlled by a chatbot.
- Marketing procedural animations as certified ASL or VSL before fluent-signer review and comprehension testing.
- Users whose hand mobility does not permit repeatable supported gestures unless a different input module is developed.

## Product form factor and accessibility

The current prototype combines a sensor glove with a wrist-mounted AMOLED module. The final design should use a washable liner and detachable sensor harness, multiple sizes, flex-sensor strain relief, haptic confirmation and a physical back or emergency control independent of touch. A production battery target should cover a school or work session, supported by measured power profiles, display dimming and light sleep.

“Standalone” means no companion phone during normal interaction. It does not mean fully offline: I Sign can remain local, while Listen and AI currently require 2.4 GHz Wi-Fi and a cloud backend. This distinction must remain visible in marketing.

# 04 — Complete user workflow

## Direction A — wearer signs to the other person

1. The wearer opens Conversation and chooses I Sign.
2. Five flex sensors measure finger bend while the QMI8658 measures wrist acceleration and rotation.
3. The ESP32-S3 produces a new 50×11 inference window approximately every 330 ms.
4. Two matching valid predictions commit a word; a neutral release is required before repeating the same word.
5. Accepted words appear as chips. Undo, Clear and Send-now provide explicit error control.
6. One second of uninterrupted neutral state ends the utterance.
7. The phrase remains visible and local speech plays for the hearing partner.

## Direction B — the other person speaks to the wearer

1. The wearer selects Listen and holds the record control while the partner speaks.
2. AURA captures mono 16-bit, 16 kHz PCM in PSRAM for up to 10 seconds.
3. The firmware synchronizes time, signs the request and uploads audio through TLS.
4. The FastAPI backend authenticates the device, checks size and quota, then sends audio to Gemini.
5. Gemini is constrained to return a faithful transcript, short display text and only allowlisted animation tokens.
6. AURA displays the text immediately, maps supported tokens to local or SD assets and uses text fallback for unsupported concepts.
7. The wearer can replay, skip, retry or return to I Sign for the next turn.

## Failure-safe behavior

| Failure | What the user sees | Safe response |
|---|---|---|
| Low gesture confidence | No word is committed; the ready or signing state remains visible. | Repeat or correct the gesture. |
| No Wi-Fi | Offline state in Listen; I Sign remains available. | Continue outbound locally or provision 2.4 GHz Wi-Fi. |
| Cloud or provider error | Short stable error and Retry action. | Never claim an interpretation; preserve local conversation state. |
| Unknown animation token | Transcript remains visible. | Use text fallback and never invent a sign. |
| Ambiguous AI prompt | Short clarification. | Do not claim an external action or guess confidently. |

## Why this interaction can beat phone typing

The advantage is situational, not universal. A user who types quickly may prefer a phone. AURA should win when the wearer already uses repeatable hand gestures, needs hands-free or rapid access to a few frequent phrases, cannot comfortably type, or values a dedicated communication state that is immediately visible to the other person. The pilot must record the tasks where AURA is chosen and the tasks where it is not.

# 05 — System architecture

[[FIG:ARCH]]

## 5.1 Hardware layer

| Subsystem | Current implementation | Why it matters |
|---|---|---|
| Main compute | ESP32-S3 at 240 MHz, 8 MB flash and Octal PSRAM. | Runs LVGL, audio, Wi-Fi, TLS and TinyML on the wearable. |
| Gesture sensing | Five flex sensors through 22 kΩ dividers; ESP32-C3 or C6 samples and sends 500 kbaud UART frames. | Direct finger-bend signals and a clean sensor-processing boundary. |
| Motion sensing | QMI8658 accelerometer and gyroscope. | Separates gestures with similar hand shapes but different motion. |
| User interface | 368×448 SH8601 AMOLED with touch. | Readable conversation, correction controls and visual feedback. |
| Audio | ES8311 microphone or codec and local speaker path. | Captures the partner’s reply and speaks for the wearer. |
| Storage | microSD over one-bit SDMMC; two OTA application slots. | Scalable animation content and safer firmware updates. |

[[FIG:SCHEMATIC]]

The external flex controller reduces ADC timing load on the main processor and allows a compact, CRC-checked sensor interface. Production should integrate this boundary into a robust detachable harness and document calibration drift, connector lifetime and sensor replacement.

## 5.2 Local TinyML and utterance pipeline

| Stage | Current rule or measurement | Commercial implication |
|---|---|---|
| Input window | 50 frames × 11 float features: accel XYZ, gyro XYZ and five flex values. | Approximately 1.65 seconds of temporal context. |
| Cadence | 33 ms sampling and a 10-frame stride. | A new inference opportunity approximately every 330 ms. |
| Vocabulary | Free, Hold, Happy, Hello, I, Meet, Name, You, Thank you and Good bye. | A ten-class technical prototype, not product vocabulary. |
| Confidence | Predictions below 0.98 are low-confidence and remain distinct from semantic Free. | Prevents uncertainty from becoming a false neutral label. |
| Stabilization | Two matching valid predictions; neutral release before repeat; maximum 32 words. | Suppresses jitter and duplicate commits. |
| Endpoint | 1,000 ms uninterrupted neutral state or Send-now. | Hands-free completion with an explicit override. |

> [!WARNING] Latency interpretation
> A reported approximately 130 ms model invocation is only one component. Physical completion also includes 0–330 ms window alignment and the 1,000 ms neutral endpoint. Cloud Listen additionally includes TLS, provider processing and rendering.

The model file is named as a quantization-aware-trained artifact, but the current runtime still expects float32 input. Fully integer inference is a future optimization only if accuracy remains acceptable. The report therefore avoids claiming a fully integer deployed model.

## 5.3 Cloud and API layer

The Python 3.12 and FastAPI service currently runs on Render. It exposes health, metrics, streaming chat and speech interpretation routes. A provider-neutral factory supports deterministic fake tests, Gemini and an OpenAI chat adapter. The deployed prototype has reported provider Gemini and model gemini-3.5-flash-lite through the health endpoint.

| Control | Implemented prototype behavior | Production hardening |
|---|---|---|
| Device authentication | HMAC-SHA256 over method, path, timestamp, nonce and body hash; constant-time comparison. | Manufacturing secret injection, rotation and revocation. |
| Transport | ESP certificate bundle and HTTPS or TLS. | Certificate lifecycle, failure telemetry and security review. |
| Provider secrets | Server-side environment variables; never stored on the wearable. | Managed secret store and least-privilege deployment identity. |
| Replay and quota | Timestamp, nonce and per-device limits held in process memory. | Shared durable state for multi-instance consistency. |
| Privacy | No prompt or response logging by default; speech diagnostics are aggregate signal metrics. | Consent notice, retention controls and deletion verification. |
| Hosting | Free Render instance suitable for prototype testing. | Always-on pilot hosting, readiness probes, private diagnostics and SLOs. |

Render’s free services spin down after 15 minutes of inactivity and can take about one minute to wake [14]. The current deployment is useful for a prototype and unsuitable for a live commercial accessibility service.

## 5.4 Animation, SD content and text fallback

The firmware contains 14 procedural two-dimensional concepts: HELLO, YES, NO, HELP, THANKS, PLEASE, SORRY, STOP, MORE, ME, YOU, WANT, NEED and EAT. It also includes six hand shapes, a 33 ms timer, a queue of up to 24 signs and skip, replay or close controls. They are technical ASL-alpha prototypes, not certified ASL or VSL assets.

| SD proof point | Observed result | Meaning |
|---|---|---|
| Card mount | 30,436 MB card mounted in approximately 52 ms. | Storage initialization is fast enough for startup. |
| Demo write | 249-byte asset written in approximately 9 ms. | Compact keyframe generation and storage work. |
| Read and parse | Five frames loaded in approximately 3 ms. | SD read speed is not the animation bottleneck. |
| Playback | Explicit debug command played the asset successfully. | Renderer and SD parser are integrated at prototype level. |

The proof shows that hundreds or thousands of compact keyframe assets can reside outside firmware. The next step is automatic, versioned token-to-file resolution with checksums and text fallback. Corpus creation, regional language choice and fluent-signer validation—not storage latency—will control scale.

## 5.5 OTA, memory and product security

| Item | Current measured state | Interpretation |
|---|---|---|
| Firmware binary | 1,920,400 bytes. | 63.7% of one 3,014,656-byte OTA slot. |
| Remaining per OTA slot | 1,094,256 bytes. | Useful feature margin, but not unlimited. |
| Embedded model | 192,244 bytes. | Model and label map update atomically with firmware. |
| Flash text and rodata | 1,316,083 and 438,644 bytes. | UI, networking, audio and ML form the major payload. |
| Static DRAM data and BSS | 23,224 and 44,208 bytes. | Does not include peak runtime heap. |
| Live speech diagnostic | About 20 KB free internal heap and 6.29 MB free PSRAM. | Internal heap needs fragmentation and soak testing. |

Two OTA slots allow a new firmware image to be written to the inactive slot while the old image remains bootable. Production safety still requires signed images, secure boot v2, flash encryption, anti-rollback, delayed health confirmation and a fleet rollout controller. Those controls are planned and are not enabled in the current development configuration.

## 5.6 Chatbot architecture status

The backend’s authenticated NDJSON chat stream and provider adapters are implemented. The device firmware contains conversation UI elements, request, retry, stop and history mechanisms. However, the current normal I Sign path intentionally uses direct local mode, so AI chat is not yet a clean separate production user mode. The competition report treats AI chat as an optional capability and roadmap, not the primary value proposition.

# 06 — Prototype and technical evidence

[[FIG:DISPLAY]]

## Evidence ledger

| Status | Capability or evidence | Claim permitted in the pitch |
|---|---|---|
| DEMONSTRATED | ESP32-S3 firmware, touchscreen UI, local gesture pipeline, local speech playback, microphone capture, Wi-Fi, TLS and cloud speech code exist in the current working tree. | A working hybrid edge-cloud prototype exists. |
| DEMONSTRATED | A partner’s speech returned transcript and HELLO or HELP animations through Render and Gemini during device testing. | Bidirectional speech-to-visual flow has been shown end-to-end. |
| MEASURED | 3,792 exported 50×11 gesture samples across ten classes; the classes are imbalanced. | A real dataset exists; balanced multi-user validation is required. |
| RESEARCH RESULT | Prior thesis text reports about 93% isolated-class accuracy and approximately 130 ms model invocation. | Laboratory result only, not continuous field accuracy. |
| MEASURED | 23 backend tests pass; SD demo read and parse is about 3 ms; current firmware binary is 1.92 MB. | Software and resource evidence is reproducible. |
| PARTIAL | Fourteen procedural concepts; normal backend-token-to-SD resolution is not yet integrated. | Animation engine exists; the language corpus and integration are early. |
| PLANNED | Validated VSL, production security, durable cloud state, certification, field reliability and paid pilots. | Roadmap commitments, not finished features. |

> [!RISK] Complete-binary demonstration risk
> The present board-only serial test profile disables the full sensor, TinyML and audio background tasks. Before the Grand Final, rebuild with serial test mode disabled and demonstrate the complete glove-to-speech and speech-to-visual flows in one frozen firmware image.

## Current one-off prototype BOM

| Component | Unit cost | Quantity | Subtotal |
|---|---|---|---|
| ESP32-S3 AMOLED 1.8 | VND 789,000 | 1 | VND 789,000 |
| ESP32-C6 SuperMini | VND 131,500 | 1 | VND 131,500 |
| Flex sensor 4.5 inch | VND 480,000 | 5 | VND 2,400,000 |
| 3D printing | VND 200,000 | 1 | VND 200,000 |
| TOTAL |  |  | VND 3,520,500 |

The documented BOM is a one-off retail prototype and excludes several commercial costs: assembly yield, any unitemized battery and packaging, warranty, certification, logistics, technical support and channel margin. It should not be described as production COGS.

## Dataset and model limitations

| Class | Exported samples |
|---|---|
| Free | 1,036 |
| Hold | 325 |
| Happy | 120 |
| Hello | 314 |
| I | 339 |
| Meet | 508 |
| Name | 220 |
| You | 436 |
| Thank you | 313 |
| Good bye | 181 |

The dataset is materially imbalanced. The repository does not yet provide a complete manifest proving held-out-user splits or continuous exact-sequence performance. Product evaluation must report user-independent top-1 accuracy, false commits, correction rate, full supported-sequence accuracy and task completion—not only isolated signs.

## Prototype demonstration script

1. Power-cycle the frozen device and show firmware or content versions.
2. Complete Wi-Fi provisioning from a clean phone if networking is part of the judging demo.
3. In I Sign, form a short supported utterance and show accepted word feedback, endpoint and local speech.
4. Use Undo or Clear once to show that recognition mistakes are correctable.
5. In Listen, ask “Hello, can you help me?” and show transcript first, then supported animations.
6. Demonstrate an unsupported word falling back to readable text rather than an invented sign.
7. Disable Wi-Fi and show that I Sign still works locally.
8. Present the measured evidence table and clearly state that the current vocabulary is a prototype.

# 07 — Innovation and competitive advantage

## The innovation is the complete system

| Innovation layer | What is distinctive | How it becomes defensible |
|---|---|---|
| Interaction | Two directions on one wearable, with correction and fallback. | Measured task completion and repeated institutional use. |
| Edge intelligence | Local temporal sensor inference instead of continuous video or raw gesture upload. | User calibration, balanced data and exact-sequence results. |
| Hybrid architecture | Local core communication plus a provider-neutral speech and AI backend. | Reliable operations, quotas, privacy and provider portability. |
| Content system | Built-in animation plus compact SD keyframes and text fallback. | A fluent-signer-reviewed VSL task corpus with regional governance. |
| Product stack | Hardware, firmware, UI, authentication, OTA and cloud designed together. | Manufacturing quality, service tooling and signed fleet updates. |
| Deployment model | Institutions provide fitting, onboarding and controlled evaluation. | Partner relationships, outcome data and low support cost per unit. |

## Advantages and honest disadvantages

| Compared with | AURA advantage | AURA disadvantage |
|---|---|---|
| Phone typing and TTS | Faster supported gestures, dedicated audio and display, no app switching. | Typing supports unlimited vocabulary immediately. |
| Captioning apps | Adds the wearer’s outgoing gesture channel and local speech output. | Mature apps are inexpensive and cover broad spoken vocabulary. |
| Camera sign recognition | No camera framing or lighting requirement for supported gestures; local core inference. | Cameras can observe two hands, face and body grammar. |
| App-dependent sign gloves | Core interface resides on the wearable, without a companion phone in normal use. | BrightSign is more mature and markets broad trainable capability. |
| Avatar apps | Combines return animation with gesture-originated input and local audio. | Existing avatar products have much stronger language content. |
| Human interpreter | Always available for routine low-stakes phrases without scheduling. | Cannot match nuanced linguistic skill or high-stakes judgment. |

> [!DARK] Defensible positioning
> AURA is an affordable, standalone, configurable gesture-controlled communication terminal with a bidirectional interface. It does not compete by promising universal translation; it competes by completing frequent tasks reliably in a controlled vocabulary.

## Potential moat

The flex sensor and ESP32 architecture can be copied. A defensible company therefore needs a compound moat:

- A user-calibrated, consented and region-specific dataset tied to exact-sequence outcomes.
- Fluent-signer-reviewed content, regional VSL governance and versioned animation packs.
- Embedded inference, device security, OTA, content compatibility and cloud operations that work as one managed product.
- Fit, durability, cleaning and replaceable modules engineered for repeated institutional use.
- Institutional partnerships, onboarding workflows, repair capability and longitudinal outcome evidence.
- Transparent claims and responsible fallbacks that earn trust in an overclaimed category.

The most important moat in assistive technology is not secrecy; it is difficult-to-replicate user trust, validation data and reliable service delivery.

# 08 — Market feasibility

## 8.1 Market context

| Evidence | Current finding | Correct interpretation |
|---|---|---|
| WHO hearing-loss fact sheet [1] | Around 430 million people require rehabilitation for disabling hearing loss; more than 700 million projected by 2050. | Establishes global social and economic need, not an AURA customer count. |
| World Federation of the Deaf [2] | More than 70 million people are estimated to belong to signing Deaf communities; no official global Deaf count exists. | More relevant to sign-language products, but still not a sales market. |
| WHO assistive technology [3] | More than 2.5 billion people need at least one assistive product; cost and availability limit access. | Supports the affordability opportunity across assistive technology. |
| Viet Nam disability survey [4] | More than 7 percent of people aged two or older, about 6.2 million, had a disability in 2016–17. | Broad, older disability context; not a current Deaf or VSL-user count. |
| Viet Nam connectivity [7] | The ministry reported smartphone use by 91.3 percent of the population in May 2026. | Supports a connected prototype, but does not guarantee reliable Wi-Fi at each site. |

Viet Nam has no current official count of VSL users who match AURA’s hand-mobility, vocabulary, affordability and training requirements. The correct startup method is bottom-up sizing from partner sites, paid placements and observed utilization.

## 8.2 Vietnamese Sign Language localization

Viet Nam does not use one completely uniform sign vocabulary. Official and linguistic sources identify at least three commonly used regional varieties, including Hanoi, Hai Phong and Ho Chi Minh City [6, 19]. Research reports substantial but incomplete vocabulary overlap. A commercial pilot should therefore:

- Begin in one region, preferably Ho Chi Minh City where the team can support users directly.
- Select 40–100 high-frequency task concepts with local Deaf and fluent VSL participants.
- Store a language, region, vocabulary and animation version with every release.
- Keep text fallback when a concept has no validated visual asset.
- Never relabel the current ASL-alpha prototype animations as Vietnamese Sign Language.

## 8.3 User, buyer and job-to-be-done

| Priority | User | Likely payer | Initial job |
|---|---|---|---|
| 1 — Beachhead | Students in special or inclusive schools and vocational centres. | School, NGO, CSR sponsor or family. | Short requests with staff, teachers and visitors. |
| 2 | Young job seekers and workers. | Employer or training program. | Confirm tasks and speak with supervisors or customers. |
| 3 | Rehabilitation and support-centre clients. | Centre, hospital, NGO or family. | Guided communication and personal calibration. |
| 4 — Later | Individual users and families. | Family or user. | Independent daily communication. |
| 5 — Later | Eligible users in public programs. | Government or provincial institution. | Subsidized access at scale. |

The user and payer are often different. B2B2C institutions are the strongest beachhead because one sale can place multiple devices, coordinate informed consent and training, and create a controlled setting for accuracy, comfort, reliability and support-cost evidence.

## 8.4 Bottom-up obtainable market

| Horizon | Planning scenario | Devices | Illustrative hardware value |
|---|---|---|---|
| Prototype validation | 5 partner sites × 10 devices | 50 | VND 245m at VND 4.9m ASP |
| Early institutional expansion | 30 sites × 15 devices | 450 | VND 2.07b at VND 4.6m ASP |
| National pilot scale | 100 sites × 20 devices | 2,000 | VND 8.60b at VND 4.3m ASP |

> [!WARNING] Interpretation
> This is a planning ladder, not a sales forecast or TAM. Replace site and device assumptions with letters of intent, deposits, utilization data and repeat orders before using them in an investor valuation.

## 8.5 Why B2B2C first

- One institutional relationship can place multiple devices and coordinate fitting, consent, training and repairs.
- Repeated task environments produce more useful evidence than uncontrolled consumer use.
- On-site staff can provide first-line support, reducing support cost per device.
- Schools, employers, NGOs and CSR programs can subsidize users who cannot pay directly.
- A paid institutional pilot proves willingness to pay more credibly than survey interest or free distribution.
- Direct B2C launch should wait until fit, cleaning, battery, calibration, returns and customer support are proven.

## 8.6 Demand validation plan

The team should not use download counts, prevalence or competition prizes as product-market fit. It should run:

1. Thirty interviews with potential users, ten with families and ten with institutional staff, with disabled participants compensated.
2. A comparison of 50 structured two-way conversations against phone typing and live captioning.
3. Deposit-backed price tests at VND 3.9m, VND 4.9m and VND 5.9m.
4. Two institutional letters of intent that specify device count, use case, evaluation responsibility and budget timing.
5. A paid 100–150 unit pilot with a purchase order, deposit or paid service component.
6. Repeat-order measurement. A second order is more valuable evidence than a large free pilot.

# 09 — Competitive landscape

> [!RISK] Major new technology threat
> Google began rolling out camera-based ASL sign-to-text through Gboard and Live Transcribe for Pixel 11 in August 2026. It can route sign-to-text into Gemini. AURA must not claim that sign-controlled AI is unique [8, 9].

## Competitive matrix

| Alternative | Core capability | Dependency or price | AURA position |
|---|---|---|---|
| Google Gboard and Live Transcribe | Camera ASL to English; nearby speech captions; text can prompt Gemini. | Pixel 11, current Gboard and limited languages or locales; Pixel 11 begins around US$899 [8, 9]. | No camera framing and local task gestures, but much narrower linguistic coverage. |
| BrightSign Glove | Trainable gesture or sign to speech and text; incoming voice recognition. | Sensor glove plus companion app; US storefront showed US$3,100 and sold out when checked [10]. | Target lower cost and phone-independent display or audio; AURA is less mature. |
| Ava | Speech captions, typed response and type-to-voice. | Phone or computer; free and paid community plans [11]. | Adds physical gesture input and local speech; Ava is cheaper and broader for captions. |
| Hand Talk | Text or voice to a three-dimensional sign avatar. | Mobile app; free or premium; no VSL [12]. | Combines both directions; present AURA animation quality and content are much earlier. |
| Sign-Speak, Vsign and Vietnamese prototypes | Camera or app-based sign recognition, learning and avatar demonstrations. | Software, beta or competition-stage; public pricing often unavailable [15–18]. | Integrated wearable, device security and offline core; must prove VSL content and field maturity. |
| Typing or human interpreter | Unlimited text or fluent nuanced interpretation. | Existing behavior; interpreter availability and cost vary. | AURA targets fast routine exchanges and always preserves human escalation. |

## Google’s advantage and AURA’s answer

Google’s camera can observe both hands, face, upper body and fingerspelling. These features are linguistically important and make a glove-only claim of superior full-ASL translation indefensible. Google also has distribution, cloud infrastructure and model scale.

AURA should compete in a narrower wedge:

- No need to stay centered in a camera frame for supported gestures.
- Core outbound gestures run locally and do not require continuous camera capture.
- Haptic and visual acceptance can tell the wearer exactly when a word is committed.
- A dedicated wearable keeps the conversation surface open without switching phone apps.
- User-specific calibration and a task vocabulary can serve non-speaking users beyond fluent signers.
- A Viet Nam institution-led product can localize content, fitting, repair and support.

These become advantages only after independent usability and willingness-to-pay evidence.

## BrightSign’s precedent

BrightSign is the closest direct hardware precedent. Its official materials advertise trainable signs, outgoing speech and incoming voice recognition through a companion mobile app [10]. Its existence validates the use case and invalidates a claim that AURA invented bidirectional sign gloves.

AURA’s proposed differentiation is:

- Integrated AMOLED, microphone, speaker and processing on the wearable.
- Local temporal inference and a provider-neutral backend.
- A target device price materially below imported specialist hardware.
- Regional Vietnamese deployment, service and content validation.
- SD-expandable visual content and signed fleet updates.

“Sold out” does not prove sales volume, and BrightSign’s public language or voice counts vary between pages. The report therefore uses only stable, source-specific claims.

## Vietnamese alternatives

- Vsign presents a camera-based Vietnamese sign-language learning and recognition beta [16].
- SignSpeak Vietnam appeared in the 2026 SV Startup context with a computer-vision and language-model concept [17].
- Lac Hong University’s Your Voice project converts signs to voice or text and won a 2026 international mobile-government award [18].
- Other university and smartphone projects demonstrate VSL lookup, practice or gesture-to-text.

These projects show local innovation and ensure AURA should not claim to be the first Vietnamese sign-language AI. Its startup claim is an integrated, two-way, wearable product stack with a disciplined deployment path.

## Proof required before comparative claims

| Claim | Proof required |
|---|---|
| Standalone wearable | Users provision, sign, listen, correct and retry without a companion phone. |
| Faster routine communication | At least 30 percent faster task completion than phone typing in a 50-conversation comparison. |
| Affordable | Three production RFQs and a gross-margin path above 40 percent at the proposed price. |
| Private edge processing | Documented data flow, no raw gesture upload, explicit microphone state and retention tests. |
| Viet Nam localization | One regional VSL task vocabulary validated by fluent signers. |
| Reliable institutional product | Field failure below 5 percent, measurable onboarding and repeat orders. |

# 10 — Business model and financial feasibility

## 10.1 Business model

| Element | Competition-ready answer |
|---|---|
| Value proposition | A phone-independent two-way communication terminal for short, frequent interactions: local gesture expression plus visual return speech. |
| Primary customer | Special or inclusive schools, vocational programs, rehabilitation centres and inclusive employers. |
| Channels | Direct pilots, Deaf and disability organizations, professional referrals, NGO or CSR deployment and later distributors. |
| Customer relationship | Fitting, user calibration, onboarding, training, one-year warranty, replaceable liner or harness and institution support. |
| Revenue | Hardware, site onboarding, optional annual AI or support allowance, replacement parts and custom institutional content packs. |
| Key resources | Embedded and ML team, validated sensor data, device or backend stack, VSL governance, supplier and pilot relationships. |
| Key partners | Deaf-led organizations, fluent signers, schools, manufacturers, suppliers, labs, NGOs, CSR sponsors and distributors. |
| Cost structure | Sensors, electronics, assembly, test, warranty, data or content work, cloud, certification, support and sales. |

> [!NOTE] Accessibility commitment
> Core offline communication must remain usable without a subscription. Avoid per-message microbilling and offer an optional institution-paid cloud allowance after an included first year.

## 10.2 Revenue streams

| Stream | Illustrative pricing | Rationale |
|---|---|---|
| Hardware | Target ASP VND 4.3–4.9m as volume improves. | Materially below specialist imported hardware, subject to RFQs. |
| Institution onboarding | VND 5–10m per site. | Fitting, training, calibration and administrative support. |
| Optional AI or support | VND 360,000 per device per year after an included year. | Quota, hosting, OTA and support; local mode remains active. |
| Replacement modules | VND 350,000–500,000. | Washable liner, detachable harness and field-replaceable wear parts. |
| Custom content | Scoped implementation service. | Validated task vocabulary or animation for a specific workflow. |
| CSR or public deployment | Contract value based on device, training and support package. | Allows a sponsor or institution to pay for beneficiaries. |

Competition prizes and research grants are financing, not recurring customer revenue.

## 10.3 Target scaled unit economics

| Target Year-2 COGS group | VND per device | Gate |
|---|---|---|
| Five sensing elements and secondary controller | 950,000 | Bulk or custom sensor qualification. |
| ESP32-S3, display, audio electronics and PCB | 850,000 | Integrated PCB and supplier quotation. |
| Battery, speaker, enclosure and textile harness | 300,000 | Design for manufacture and size range. |
| Assembly, calibration, test and packaging | 200,000 | Standard jig and measured yield. |
| Freight, scrap and warranty reserve | 200,000 | Pilot failure and return data. |
| TARGET TOTAL | 2,500,000 | Unproven until RFQs and a pilot build. |

> [!RISK] Dominant cost risk
> Five retail flex sensors currently cost VND 2.4m, or approximately 68 percent of the documented prototype BOM. A VND 2.5m production COGS is impossible unless AURA qualifies lower-cost bulk or custom sensing and validates durability.

## 10.4 Customer LTV and COCA hypotheses

| Metric | Consumer device hypothesis | Ten-device institution hypothesis |
|---|---|---|
| Initial hardware gross contribution | VND 2.1m at VND 4.6m ASP and VND 2.5m COGS. | Approximately VND 21m. |
| Other expected contribution | About VND 176k service plus VND 80k accessories over three years. | About VND 4.9m deployment contribution before renewals. |
| Gross-contribution LTV | Approximately VND 2.36m. | Approximately VND 25.9m before renewals. |
| Target COCA | No more than VND 600k. | VND 6–7m including demos, travel and sales time. |
| Target LTV to COCA | Approximately 3.9 times. | Approximately 3.7–4.3 times. |

These are decision thresholds, not observed values. Real COCA must include staff time, travel, demonstration units, unsuccessful opportunities, channel commissions and returns—not only advertising.

## 10.5 Illustrative three-year base case

| Metric | Year 1 | Year 2 | Year 3 |
|---|---|---|---|
| Devices sold | 150 | 900 | 3,000 |
| Hardware ASP | VND 4.9m | VND 4.6m | VND 4.3m |
| Total revenue | VND 815m | VND 4,420m | VND 13,750m |
| Hardware COGS per device | VND 3.1m | VND 2.5m | VND 2.0m |
| Total COGS | VND 489m | VND 2,320m | VND 6,170m |
| Gross profit | VND 326m | VND 2,100m | VND 7,580m |
| Gross margin | 40.0 percent | 47.5 percent | 55.1 percent |
| Operating expenses | VND 1,350m | VND 2,600m | VND 5,200m |
| EBITDA | minus VND 1,024m | minus VND 500m | VND 2,380m |
| Cumulative EBITDA | minus VND 1,024m | minus VND 1,524m | VND 856m |

[[FIG:FINANCE]]

The scenario is pre-tax and excludes interest, depreciation and working-capital changes. Operating expense includes engineering and ML, accessibility research and participant compensation, product design, certification and tooling, sales and support, cloud and administration.

At Year-3 economics, hardware contribution is approximately VND 2.3m per device. After an estimated VND 680m service contribution, annual operating break-even is roughly 1,966 devices, or about 164 per month. Break-even without service contribution is approximately 2,261 devices.

If Year-3 unit COGS remains VND 2.5m instead of reaching VND 2.0m, EBITDA falls by VND 1.5b. If only 1,500 devices sell in Year 3, the company remains loss-making by approximately VND 1.07b. Sales volume and sensor cost reduction are the two dominant assumptions.

## 10.6 Financing requirement and ROI

The modeled cumulative operating loss through Year 2 is approximately VND 1.524b. An initial VND 2.5b financing package, about US$96,000 at VND 26,000 per dollar, provides room for operating loss, pilot tooling, inventory and contingency.

| Use | Share | Purpose |
|---|---|---|
| Design for manufacture and pilot inventory | 30 percent | Sensor qualification, tooling, fixtures and controlled builds. |
| Embedded, ML, backend and security | 25 percent | Reliability, data pipeline, durable cloud and signed updates. |
| Accessibility co-design and data | 20 percent | Participant compensation, regional VSL vocabulary and validation. |
| Certification and quality | 15 percent | Battery, radio, safety, durability, privacy and quality systems. |
| Sales and working-capital buffer | 10 percent | Institution demos, support process and contingency. |

Illustrative simple three-year operating ROI is VND 856m cumulative EBITDA divided by VND 2.5b initial capital, or approximately 34 percent. This is not an investor IRR, cash return or company valuation. Year-3 growth may also require a VND 1.0–1.5b working-capital facility because institutional receivables and component inventory consume cash even when EBITDA is positive.

## 10.7 Commercial validation thresholds

| Assumption | Experiment | Minimum continuation criterion |
|---|---|---|
| Production cost is achievable | Three supplier or manufacturer RFQs at 100, 500 and 2,000 units. | No more than VND 3.1m at 150 units and VND 2.5m near 900. |
| Price is credible | Deposit-backed tests at three prices. | Paid demand with a gross-margin path above 40 percent. |
| Institution channel works | Eight to twelve structured pilots. | At least 50 percent pilot-to-paid conversion. |
| Subscription has value | Renewal offer after the included year. | At least 30–35 percent opt in without disabling local mode. |
| Support is sustainable | Track onboarding hours, tickets, repairs and returns. | Warranty reserve no more than 5 percent of hardware revenue. |

# 11 — SWOT analysis

| Strengths — internal | Weaknesses — internal |
|---|---|
| Working edge-cloud prototype and dedicated AMOLED interaction; bidirectional loop; local outbound communication; integrated display, microphone, speaker, Wi-Fi, TinyML, OTA and SD; real dataset and research foundation. | Ten-class imbalanced vocabulary; one glove misses two-hand and non-manual grammar; animations lack linguistic validation; comfort and battery need field proof; production security and durable cloud are unfinished. |

| Opportunities — external | Threats — external |
|---|---|
| Vietnamese institutions need practical inclusion tools; assistive technology access remains constrained by cost; CSR, NGO and public channels can subsidize access; task-specific workplace vocabulary creates measurable value; versioned SD content supports expansion. | Google and camera AI improve rapidly; BrightSign sets a maturity benchmark; overclaiming damages trust; flex-sensor cost or durability can destroy margins; cloud pricing changes; institutional procurement can be slow. |

## Strategic conclusions

1. Narrow v1 to validated, high-frequency tasks where sensor input can outperform typing.
2. Build a Vietnam-region content and partner moat rather than competing with Google on unrestricted ASL.
3. Treat sensor COGS, field reliability, comfort and paid conversion as scale gates.
4. Keep essential communication offline and make cloud AI an optional augmentation.
5. Lead with user outcomes and transparent limitations; credibility is a competitive asset.

# 12 — Development and go-to-market strategy

[[FIG:PILOT]]

## Evidence-gated roadmap

| Stage | Technical deliverables | Market deliverables | Go or no-go gate |
|---|---|---|---|
| 0–3 months: freeze and discovery | Commit working tree; production binary without serial-test mode; persistent endpoint; benchmark plan. | 30 user interviews, 10 families, 10 staff; define ten frequent conversations. | Users want the form factor and task set; integrated demo is repeatable. |
| 3–6 months: usability alpha | 40–60 core gestures; calibration; automatic SD mapping; haptics; power profiling. | 20 devices at two institutions for six to eight weeks. | At least 80 percent independent completion; no material safety or comfort issue. |
| 6–12 months: paid pilot | Production PCB or harness; signed OTA; secure secrets; durable backend and diagnostics. | 100–150 units across 8–12 sites; purchase order, deposit or paid service; three RFQs. | At least 50 percent pilot conversion; COGS no more than VND 3.1m at 150 units. |
| 12–24 months: regional launch | 100-gesture task vocabulary, reliability tests, certification and manufacturing QA. | Institution referrals, employers, distributors and guarded B2C preorder. | Repeat orders, field failure below 5 percent and gross-margin path above 40 percent. |
| 24–36 months: scale | Second-glove or camera research only if user evidence supports it; multilingual packs. | 100-site national pilot and CSR or public-procurement readiness. | Annual break-even path near 2,000 devices without losing outcome quality. |

## Firmware and cloud production roadmap

- Freeze versions of firmware, TinyML model, label map, animation pack and backend contract in a compatibility manifest.
- Disable serial chat test mode and rerun the full glove, audio and network stack in one image.
- Persist the cloud endpoint and remove runtime-only prototype configuration from normal use.
- Replace process-local nonce, quota and idempotency state with a shared durable store.
- Store backend provider keys in a managed secret service and implement device secret rotation and revocation.
- Enable secure boot v2, flash encryption, encrypted NVS, signed OTA and anti-rollback.
- Confirm new firmware only after display, storage, model and network health checks pass.
- Implement staged fleet rollout, crash and latency telemetry, rollback criteria and signed content updates.
- Move from free sleeping Render hosting to an always-on pilot service before a public demonstration or institutional trial.

## Grand Final live-demo checklist

- Freeze the exact firmware and backend versions and rehearse after a complete power cycle.
- Use an always-on backend or pre-wake Render; show offline I Sign even if cloud fails.
- Demonstrate a complete two-turn conversation, not isolated animation playback.
- Show Undo or Retry and an unknown-token text fallback.
- Carry a recorded video, printed architecture and evidence table as backup.
- State the supported vocabulary and limitations before judges need to expose them.

# 13 — Human resources and execution model

| Member | Current role | Primary accountability for the next phase |
|---|---|---|
| Hồ Đức Huy | Project Leader | Partner discovery, competition narrative, schedule, pilot governance and evidence review. |
| Bành Minh Thành | Technical Lead | Architecture, integration, production build and technical risk closure. |
| Hồng Quốc Phong | AI Developer | Gesture inference, cloud speech or AI, instrumentation and release evidence. |
| Trần Gia Bảo | Technical Lead | Application and UI, correction workflow and accessibility usability. |
| Ngô Vĩnh Phúc | Technical Lead | Prototype mechanics, harness, sensor durability and design for manufacture. |
| Nguyễn Minh Phúc | AI Model Trainer | Balanced dataset, held-out-user tests, calibration and sequence metrics. |
| Dr. Lê Trọng Nhân | Mentor | Research quality, technical review, university resources and external validation. |

## Critical capability gaps

| Gap | Why it is critical | Proposed solution |
|---|---|---|
| Deaf-led product governance | Prevents terminology, workflow and trust failures. | Paid advisory group with decision rights over vocabulary and claims. |
| Fluent VSL linguistics | Animations and regional vocabulary require language expertise. | Partner with educators, interpreters and one regional community. |
| Industrial and product design | Comfort, cleaning, sizing and strain relief determine adoption. | Short DFM engagement plus textile and sensor supplier support. |
| Quality and certification | Radio, battery, wearability and warranty cannot be improvised. | Testing laboratory and contract-manufacturer quality lead. |
| Institutional sales and support | Student engineering capacity is not a service operation. | Pilot coordinator, standard onboarding, diagnostics and repair process. |

## Operating cadence

- Weekly evidence review covering user outcomes, false commits, field defects, latency, cost and unresolved risks.
- Two-week product increments with a tagged compatibility matrix across firmware, backend, model and content.
- Monthly paid advisory review with Deaf and fluent-signer participants.
- Quarterly go or no-go checkpoint against validation gates, not feature count.
- One claim register records the source, date and confidence behind each competition or sales statement.

# 14 — Social and community contribution

## Theory of change

| Inputs | Activities | Outputs | Near-term outcomes | Long-term ambition |
|---|---|---|---|---|
| Wearable prototype, team, partner institutions, Deaf advisors and pilot funding. | Co-design, training, calibration, supported conversations, repairs and evaluation. | Validated vocabulary, deployed devices, trained users or staff and accessible support. | Faster routine communication, fewer abandoned interactions and greater independence. | Affordable locally supported communication across education, work and public services. |

## Impact metrics

| Metric | Pilot target | Why it matters |
|---|---|---|
| Independent task completion | At least 80 percent provision, sign, listen, correct and retry without staff help. | Measures agency rather than only model accuracy. |
| Conversation success | At least 80 percent mutual understanding across supported conversations. | Tests the complete two-way outcome. |
| Time advantage | At least 30 percent faster than phone typing on selected routine tasks. | Proves incremental value over a free substitute. |
| False commits | Fewer than one false word per five idle minutes. | Protects trust and reduces embarrassment. |
| Field reliability | Less than 5 percent device failure during the paid pilot. | Supports warranty and institutional use. |
| User-defined preference | Most users choose AURA for at least one repeated task. | Respects user preference over engineering enthusiasm. |
| Equity | Report outcomes by gender, age, signing preference, site and ability to pay. | Reveals exclusion and subsidy needs. |

## Responsible innovation commitments

- Pay disabled participants and fluent signers for product, dataset and content work.
- Publish the supported vocabulary and the circumstances where AURA should not be used.
- Do not retain conversations by default; provide an explicit microphone state and plain-language privacy notice.
- Maintain a qualified interpreter or human escalation path for high-stakes contexts.
- Do not disable essential offline communication when a subscription expires.
- Use replaceable, washable and repairable modules to reduce hygiene barriers and e-waste.
- Report adverse usability outcomes and redesign when users reject the form factor.

# 15 — Risk register and pilot acceptance

## Risk register

| Risk | Probability or impact | Mitigation and measurable gate |
|---|---|---|
| Linguistic overclaiming | High or critical | Narrow claims, paid fluent-signer governance and at least 80 percent concept comprehension before validation. |
| Cross-user recognition | High or high | Calibration, balanced data, core top-1 at least 90 percent and exact sequence at least 85 percent on held-out users. |
| One-glove limitation | Certain or high | Restrict v1 to compatible one-hand tasks, text fallback and later second-glove or camera research. |
| Comfort, cleaning and fit | Medium or high | Washable liner, detachable electronics, sizes and a four-week wear review. |
| Sensor cost or durability | High or high | Three RFQs, alternate sensing and COGS gates at 150 and 900 units. |
| Cloud outage or vendor change | Medium or medium | Preserve local I Sign, provider-neutral adapters, quotas and always-on pilot hosting. |
| Security and privacy | Medium or critical | Secure boot, encryption, signed OTA, revocation, data minimization and security review. |
| Slow institutional sales | Medium or high | Small paid pilots, deposits or POs, multiple segments and at least 50 percent conversion. |
| Support burden | Medium or high | Standard onboarding, diagnostics and replaceable modules; measure tickets and repair time. |
| Working capital | Medium or high | Deposits, staged manufacturing, supplier terms and purchase-order financing. |

## Pilot acceptance criteria

| Domain | Minimum criterion |
|---|---|
| Recognition | Core top-1 at least 90 percent; exact supported sequence at least 85 percent; fewer than one false commit per five idle minutes. |
| Conversation | At least 80 percent mutual understanding and 30 percent faster supported tasks than phone typing. |
| Usability | At least 80 percent independently provision, sign, listen, correct and retry. |
| Reliability | No crash in an eight-hour soak and field failure below 5 percent. |
| Latency | Record real speech-path p50 and p95; warm-network first chat text p50 at most 2.5 seconds and p95 at most 5 seconds. |
| Commercial | Three RFQs, at least 50 percent paid conversion, gross-margin path above 40 percent and measured support cost. |
| Content | One regional vocabulary validated by fluent VSL users; unsupported concepts retain text fallback. |
| Security | Signed release, protected secrets, durable replay or quota state and a device revocation process. |

## Ethics and high-stakes safeguards

AURA should never silently transform uncertainty into confident communication. The screen should show when a phrase is recognized, transcribed, shortened or unsupported. Medical, legal, emergency and formal educational interactions require a human escalation path. The company must publish a plain-language limitations statement and train institutional staff not to treat the device as a certified interpreter.

# 16 — Competition objectives and startup ask

## What the team seeks from BKI

| Need | Specific ask | Deliverable after support |
|---|---|---|
| User validation | Introductions to Deaf-led organizations, schools and inclusive employers. | Two pilot partners and a compensated advisory group. |
| Product expertise | Mentoring in DFM, wearables, certification and quality. | Pilot-ready harness or PCB, supplier RFQs and reliability plan. |
| Commercial discipline | Challenge pricing, channels, COCA and institutional sales assumptions. | Paid-pilot offer, sales funnel and evidence-backed unit economics. |
| Capital | Prize, grant and investor introductions for the VND 2.5b pilot program. | 20-device usability alpha followed by a 100–150 unit paid pilot. |
| Credibility | Independent technical, accessibility and ethics review. | Defensible claims and a transparent pilot report. |

> [!DARK] Twelve-month outcome
> One regional task vocabulary; a 20-device usability study; production RFQs; a signed security and OTA release; two institutional letters of intent; and the first paid 100–150 unit pilot.

## Closing case

AURA began as a local sign-to-speech research prototype. The judge’s objection revealed that one-direction translation was not enough. The team responded by engineering the reverse channel: microphone capture, authenticated cloud speech interpretation, readable text and local animation on the same wearable. That shift—from recognizing signs to completing a conversation—is the startup opportunity.

The project is investable only if it remains disciplined. Its current ten-class vocabulary, one-glove limitations, prototype animations, retail sensor cost and free cloud hosting are not hidden; they define the validation plan. The proposed company wins by building a trustworthy, affordable task-communication product with users, not by claiming to have solved all sign language.

BKI can help AURA convert demonstrated technology into measurable independence: fewer abandoned conversations, faster routine tasks, accessible participation and a sustainable local service model.

> [!DARK] Final positioning
> AURA is the standalone two-way communication wearable that turns supported gestures into speech and nearby speech into readable visual responses, designed for affordable, validated routine communication in Viet Nam.

# R — References

## External evidence checked 22 August 2026

1. [World Health Organization — Deafness and hearing loss, 3 March 2026](https://www.who.int/news-room/fact-sheets/detail/deafness-and-hearing-loss)
2. [World Federation of the Deaf — FAQs, global signing-community estimate and terminology](https://wfdeaf.org/contact/faqs/)
3. [World Health Organization — Assistive technology fact sheet](https://www.who.int/news-room/fact-sheets/detail/assistive-technology)
4. [UNICEF and GSO — Viet Nam national disability survey, key findings](https://www.unicef.org/vietnam/press-releases/launch-key-findings-viet-nams-first-large-scale-national-survey-people-disabilities)
5. [Government of Viet Nam — Decision 1190/QĐ-TTg on disability support 2021–2030](https://vanban.chinhphu.vn/?docid=200676&pageid=27160)
6. [Ministry of Education and Training — Vietnamese sign-language resource](https://qipedc.moet.gov.vn/slang1)
7. [Ministry of Science and Technology — Viet Nam connectivity statistics, May 2026](https://beta-en.mic.gov.vn/vietnam-has-1105-million-mobile-internet-subscriptions-197260506151607177.htm)
8. [Google Gboard Help — Use sign-to-text](https://support.google.com/gboard/answer/17468449)
9. [Google DeepMind — Putting sign language AI into users’ hands, August 2026](https://deepmind.google/blog/putting-sign-language-ai-into-users-hands/)
10. [BrightSign Glove — product overview](https://www.brightsignglove.com/)
11. [Ava — captioning plans and pricing](https://www.ava.me/pricing)
12. [Hand Talk — sign-language avatar application](https://www.handtalk.me/en/app/)
13. [Google Gemini API — pricing](https://ai.google.dev/gemini-api/docs/pricing?hl=en)
14. [Render — free instance limitations](https://render.com/docs/free)
15. [Sign-Speak — enterprise ASL recognition and avatar services](https://www.sign-speak.com/for-enterprises)
16. [Vsign — Vietnamese sign-language beta](https://vsign.live/)
17. [SignSpeak Vietnam — competition-stage VSL project](https://signspeak.info/)
18. [VietnamPlus — Lac Hong University Your Voice project](https://www.vietnamplus.vn/thiet-ke-thanh-cong-phan-mem-ho-tro-nguoi-khiem-thinh-post1100645.amp)
19. [Centre for Sign Linguistics and Deaf Studies — Vietnamese regional varieties](https://www.cslds.org/apsl/research.php?id=1)

## Repository evidence consulted

- Current working tree on feature/two-way-conversation at commit e1f41c2, including uncommitted Wi-Fi, speech, animation and SD-card changes.
- ANTIGRAVITY_HANDOFF.md and CLOUD_BACKEND_ARCHITECTURE.md.
- Firmware AI, utterance, Wi-Fi, speech, OTA, animation and SD services; FastAPI backend and tests.
- Thesis hardware, dataset, model, performance and prototype-cost documentation.
- Prior Round 2 report and presentation for team identity and historical claims. Incorrect legacy claims were not repeated.

# A — Appendix: form-ready crosswalk and claim register

## Transfer into the official registration template

| Form section | Recommended answer or attachment |
|---|---|
| Summary, maximum 500 words | Use Section 01. |
| Detailed idea, minimum 300 words | Use Sections 02–05 and lead with the bidirectional workflow. |
| Prototype | Use Section 06 plus a video of one complete two-turn conversation, correction and offline fallback. |
| Market feasibility | Use Sections 08–09 and keep prevalence, beachhead and bottom-up SOM distinct. |
| Business model | Use Section 10 and label price, COGS, LTV, COCA, forecast and ROI as hypotheses. |
| SWOT | Use Section 11 with its strategic conclusions. |
| Development strategy | Use Section 12 and the validation gates in Section 15. |
| Human resources | Use Section 13 and recruit the listed partner capabilities. |
| Community contribution | Use Section 14 and lead with task completion and agency. |
| Team aspirations | Use Section 16 and request partners, DFM expertise, capital and review. |

## Pitch-safe claim register

| Say this | Do not say this |
|---|---|
| Configurable one-hand gesture communication interface. | Universal ASL or VSL translator. |
| Two-way communication with local gesture expression and cloud-assisted visual return speech. | Fully offline bidirectional translation. |
| Prior research reports about 93 percent isolated-class accuracy. | 93 percent accurate in real conversations. |
| Fourteen ASL-alpha procedural concepts pending fluent-signer validation. | Fourteen certified ASL signs. |
| Target price below imported specialist hardware, subject to RFQs. | Guaranteed low-cost mass production. |
| Prototype backend runs on Render and Gemini; production migration is planned. | Production-grade cloud service. |
| WHO estimates 430 million need rehabilitation for disabling hearing loss. | 430 million people are mute or are AURA customers. |
| Supports routine low-stakes communication with human escalation. | Replaces interpreters. |

> [!WARNING] Final filing check
> Verify contacts, update pilot or partner commitments signed after 22 August 2026, recheck competitor prices and replace illustrative commercial assumptions with measured evidence as it becomes available.
