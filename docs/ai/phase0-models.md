# WARDEN-AI Phase 0: candidate models, files and risks

Read from the Hugging Face API (`/api/models/<id>?blobs=true`) and the model cards on 2026-12-22.
Nothing has been downloaded. Facts are as stated by the cards; "not stated" means the card does not say.
No figure below is ours; benchmark numbers are the model authors' figures.

## Summary

| Model | Task | Weights format | Files we would download | Size | Licence | Concern |
|---|---|---|---|---|---|---|
| LibreYOLO/LibreRTDETRv2s-obb | oriented object detection (DOTA 1.0) | `.pt` only (pickle) | `LibreRTDETRv2s-obb.pt` | 33,265,591 B | Apache-2.0 | pickle; input size and class list not stated on card |
| LibreYOLO/LibreRiODETRv2s-obb | oriented object detection (DOTA-v1.0, 15 classes, 1024 px) | `.pt` only (pickle) | `LibreRiODETRv2s-obb.pt` | 35,814,980 B | Apache-2.0 (card: upstream later relicensed to AGPL-3.0; port relies on initial Apache grant) | pickle; class names not on card |
| google/owlv2-base-patch16-ensemble | text-queried (zero-shot) detection | `model.safetensors` (also a pickle `.bin`, not needed) | `model.safetensors`, `config.json`, `preprocessor_config.json`, `tokenizer_config.json`, `vocab.json`, `merges.txt`, `special_tokens_map.json`, `added_tokens.json` | 619,918,824 + 1,586,708 B config/tokenizer = 621,505,532 B | Apache-2.0 | largest model (155 M params, F32); needs `transformers` |
| NickWright/OmniCloudMask **V4** | cloud / thin cloud / shadow segmentation, R-G-NIR | safetensors | `PM_model_OCM_7.97_R_G_NIR_3_smp_edgenext_small.usi_in1k_PT_state.safetensors`, `PM_model_OCM_7.97_R_G_NIR_3_smp_regnety_004.pycls_in1k_PT_state.safetensors` | 30,711,472 + 27,094,520 = 57,805,992 B | MIT (V2-V4); V1 is CC BY-NC 4.0 | the `omnicloudmask` package downloads weights itself on first use (V1 from a Google Drive mirror as `.pth`); must be given local files and run offline |
| ibm-nasa-geospatial/Prithvi-EO-2.0-300M-BurnScars | burn-scar segmentation, 6 HLS bands, 512x512 chips | `.pt` only (pickle) | `Prithvi_EO_V2_300M_BurnScars.pt`, `config.json`, `burn_scars_config.yaml`, `inference.py` (to read, not run blindly) | 1,297,798,380 + 15,602 B | Apache-2.0 | pickle; 1.3 GB; needs TerraTorch; six spectral bands (not RGB) |

Not to be downloaded even though they are in the repos: OWLv2 `pytorch_model.bin` (pickle duplicate),
OmniCloudMask V1/V2/V3 files, the Prithvi `examples/*.tif` (sample imagery: test images must come from
`data/my_images/`) and `splits/*.txt` (dataset split lists).

Total if all five are approved with the files above: 2,046,206,077 B (about 1.9 GiB).

## Class lists and input formats, as stated

- OmniCloudMask (card table): 0 Clear, 1 Thick cloud, 2 Thin cloud, 3 Cloud shadow (follows CloudSEN12).
  Input `(3, H, W)` Red, Green, NIR; 10-50 m resolution (5-50 m for V3 and V4). Patch size and
  normalisation: not stated on the card.
- Prithvi BurnScars (card): bands Blue, Green, Red, Narrow NIR, SWIR, SWIR 2; labels 0 no burn, 1 burned,
  -1 no data/clouds; 512x512 chips. Normalisation: not stated on the card (expected in the config files).
- RiO-DETRv2-S: 15 DOTA-v1.0 classes, 1024 px input; names not on the card.
- RT-DETRv2-S OBB: input size and classes not stated.
- OWLv2: classes are the text queries we give it; preprocessing in `preprocessor_config.json` (not yet read).

Where the card does not state something, Phase 1 will read the downloaded config files; nothing will be
assumed.

## Authors' published figures (not reproduced by us)

- Prithvi-EO-2.0-300M-BurnScars, card table, HLS Burn Scars splits, UNetDecoder, best of five runs:
  test IoU burned 87.52, test mIoU 93.00, val IoU burned 84.28, val mIoU 90.95.
- The other four cards give no benchmark numbers.

## Pickle risk

Three of the five models ship only PyTorch `.pt` checkpoints. Loading a pickle can execute arbitrary code.
Proposed handling, only after approval: download into an empty quarantine directory; inspect with
`pickletools` / `zipfile` listing without unpickling; then convert to safetensors in an isolated container
(no network, read-only input, separate user) using `torch.load(weights_only=True)`; if that refuses the
file, stop and report. Only the converted safetensors and their SHA-256 hashes enter the payload image;
the guard verifies those hashes before the payload starts.

## Open questions for the user

1. GPU (model, VRAM) and RAM of the machine that will run inference.
2. Which models to approve (all five, or a subset).
3. Approval of the pickle conversion procedure above for the `.pt` models.
4. Test images in `data/my_images/` (folder is currently empty), with their band layout (RGB only, or
   multispectral).
