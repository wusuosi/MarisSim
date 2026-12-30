<div align="center">

<h1>🌊 MarisSim</h1>
<h3>A Physics-Based Simulator for Coherent Forward-Looking Sonar Imaging</h3>

<p>
  <a href="https://arxiv.org/abs/XXXX.XXXXX"><img src="https://img.shields.io/badge/arXiv-Preprint%20(Coming%20Soon)-b31b1b?style=for-the-badge&logo=arxiv&logoColor=white" alt="arXiv Preprint"></a>
  <a href="#-citation"><img src="https://img.shields.io/badge/BibTeX-Cite-d97706?style=for-the-badge&logo=latex&logoColor=white" alt="BibTeX"></a>
  <a href="https://github.com/wusuosi/ocean-acoustic-fls"><img src="https://img.shields.io/badge/Acoustic%20Kernel-ocean--acoustic--fls-b45309?style=for-the-badge&logo=nvidia&logoColor=white" alt="Acoustic Kernel"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-059669?style=for-the-badge" alt="MIT License"></a>
</p>

<p>
  <img src="https://img.shields.io/badge/Unreal%20Engine-5.9-0E1128?style=flat-square&logo=unrealengine&logoColor=white" alt="UE 5.9">
  <img src="https://img.shields.io/badge/CUDA-12.4-76B900?style=flat-square&logo=nvidia&logoColor=white" alt="CUDA 12.4">
  <img src="https://img.shields.io/badge/OptiX-8.1-76B900?style=flat-square&logo=nvidia&logoColor=white" alt="OptiX 8.1">
  <img src="https://img.shields.io/badge/Rust-6--DOF%20Runtime-DEA584?style=flat-square&logo=rust&logoColor=black" alt="Rust">
  <img src="https://img.shields.io/badge/Python-3.11-3776AB?style=flat-square&logo=python&logoColor=white" alt="Python 3.11">
</p>

<p>
  <b>Meng Xiao</b>, <b>Wenjie Lu</b>, <b>Yapeng Zhou</b>, <b>Mingkai Huang</b>, <b>Wenxiao Ke</b>, <b>Binyu Nie</b>, and <b>Xiaohong Chen</b><br>
  <sub>College of Artificial Intelligence, Harbin Institute of Technology, Shenzhen</sub>
</p>

<br>

<img src="assets/demo_sim_sync.gif" width="94%" alt="MarisSim Synchronized Underwater RGB and Coherent FLS">

<p><sub>
  <b>Real Underwater Camera (RGB)</b> &nbsp;&nbsp;·&nbsp;&nbsp; <b>Real Oculus M1200d (2.1 MHz)</b> &nbsp;&nbsp;·&nbsp;&nbsp; <b>MarisSim Coherent FLS</b><br>
  Zero-shot transfer on Play 5 — no per-sequence refitting.
</sub></p>

</div>

---

> ### 🔥 News
> - **[2026.12]** Our paper ***MarisSim: A Physics-Based Simulator for Coherent Forward-Looking Sonar Imaging*** is prepared for **arXiv** submission (`XXXX.XXXXX` will be updated upon posting).
> - **[2026.12]** Full simulator code and the standalone CUDA/OptiX acoustic kernel ([`wusuosi/ocean-acoustic-fls`](https://github.com/wusuosi/ocean-acoustic-fls)) are open-sourced under the MIT License.

---

## ✨ Highlights

At **2.1 MHz**, a reflector displacement of just **0.179 mm** reverses the round-trip acoustic phase, causing near-complete destructive interference. Conventional robotics simulators discard phase before summation and miss these coherent effects.

**MarisSim** bridges **Unreal Engine 5.9**, a **Rust 6-DOF physics runtime**, and a custom **CUDA / OptiX coherent acoustic kernel** to simulate end-to-end forward-looking sonar (FLS) imaging alongside physically modeled underwater optics — generating **paired clean & noisy complex IQ** for downstream perception and sim-to-real transfer.

| Metric | Value | Note |
| :--- | :---: | :--- |
| **Single-band ping latency** | **`6.45 ms`** | NVIDIA RTX 3090 (CUDA + OptiX) |
| **Phase-cancellation sensitivity** | **`0.179 mm`** | Half-wavelength at `2.1 MHz` |
| **Real tank validation** | **`2,273 pings`** | Oculus M1200d HF (`2.1 MHz`) + 4 3D baselines |
| **Sim-to-real segmentation** | **`23.76% IoU`** | **`92.7%`** of real-data-trained model performance |
| **Paired data output** | **`Clean + Noisy IQ`** | Split pre-LNA + semantic / range / normal GT |

---

## 🏗️ System Architecture

<div align="center">
  <img src="assets/fig_pipeline.png" width="94%" alt="MarisSim Coherent Acoustic Simulation Pipeline">
</div>

- **OptiX Scene Traversal & Coherent Interaction**: 2D Sobol' sector launch across *K* subbands, recursive multipath traversal (up to 4 bounces with MIS), reciprocal energy-conserving rough-surface scattering (elastic & layered boundaries), and dual-weight broadband transport.
- **CUDA Element Synthesis, Beamforming & Receiver**: Per-element continuous delay deposition (6-tap pulse, 9-digit integer atomic superaccumulator), spherical-focus near-field DAS with Kaiser tapering, and pre-LNA split producing strictly paired **clean** and **noisy** complex IQ (electronic noise, gain/phase errors, Rapp amplifier saturation, quantization, and display compression).
- **Optional Environmental Modules**: Gerstner / height-field free surfaces, stratified sound-speed profiles, François–Garrison seawater absorption, suspended sediment scattering, and resonant microbubble clouds.

---

## 🎬 Visual Showcase

### 1. Multimodal Zero-Shot Transfer (Real vs. MarisSim)

Held-out **Play 5** frames (`#0213`, `#0633`, `#1055`) comparing real tank sonar and refraction-corrected optical camera against MarisSim UE FLS and `LabCamera` (`EV100 4.5`):

<div align="center">
  <img src="assets/fig_multimodal_wall.png" width="96%" alt="MarisSim Multimodal Comparison">
  <p><sub>
    <b>Real M1200d FLS</b> &nbsp;&nbsp;·&nbsp;&nbsp; <b>MarisSim UE FLS</b> &nbsp;&nbsp;·&nbsp;&nbsp; <b>Real Underwater Camera</b> &nbsp;&nbsp;·&nbsp;&nbsp; <b>UE5 LabCamera (EV100 4.5)</b>
  </sub></p>
</div>

### 2. Dynamic Bubble & Suspended Sediment Plume Acoustic Shadowing

Real-time CUDA/OptiX volume scattering coupling bimodal suspended sediment (`100 mg/L`) and resonant microbubbles (`10⁻⁶` void fraction) drifting across the beam field — producing bright plume backscatter and dramatic **`-25 dB`** shadowing on the target behind:

<div align="center">
  <img src="assets/demo_bubble_plume.gif" width="68%" alt="MarisSim Drifting Bubble and Sediment Plume">
  <p><sub>Drifting gas–sediment plume rendered with CUDA/OptiX volume scattering (Oculus Copper).</sub></p>
</div>

---

## 📁 Repository Structure

```text
MarisSim/
├── assets/                   # README GIF demos and showcase figures
├── configs/                  # Acoustic physics profiles, sim2real & vehicle configs
├── python/marissim/          # Python SDK, Gymnasium env, polar & eval tools
├── runtime/                  # Rust 6-DOF vehicle dynamics & IPC runtime
├── scripts/                  # Build, launch, calibration, replay & hygiene scripts
├── tests/                    # Python & C++ unit/verification tests
├── third_party/
│   └── ocean-acoustic-fls/   # CUDA/OptiX coherent acoustic kernel (submodule)
└── unreal/                   # Unreal Engine 5.9 project & plugins (core, water, bridge)
```

---

## 🚀 Quick Start

### Prerequisites
- Linux (x86_64) with NVIDIA GPU supporting **OptiX 8.1**
- **Unreal Engine 5.9**, **Rust / Cargo**, **Python 3.11**, **CMake ≥ 3.22**, **C++20 compiler**, **CUDA Toolkit 12.4+**

### Clone & Build
```bash
git clone --recurse-submodules https://github.com/wusuosi/MarisSim.git
cd MarisSim
git config core.hooksPath .githooks

python3.11 -m venv .venv
source .venv/bin/activate
python -m pip install -r requirements.txt

export UE59_ROOT="$HOME/UE/5.9.0"          # Point to your UE 5.9 installation
export PYTHONPATH="$PWD/python:$PWD/third_party/ocean-acoustic-fls/bindings/python${PYTHONPATH:+:$PYTHONPATH}"

ACOUSTIC_CUDA_ARCH=86 BUILD_ACOUSTIC_CORE=1 ./scripts/build_all.sh
./scripts/launch_marissim.sh
```

> **Note**: Large scene assets, raw tank recordings, and experiment outputs are stored separately. Some replay, analysis, and training scripts additionally require `scipy` or `torch`.

---

## 📄 Paper & Citation

- **Paper Title**: *MarisSim: A Physics-Based Simulator for Coherent Forward-Looking Sonar Imaging*
- **Preprint (arXiv)**: [`https://arxiv.org/abs/XXXX.XXXXX`](https://arxiv.org/abs/XXXX.XXXXX) *(placeholder — to be updated once arXiv assigns an ID)*
- **Acoustic Kernel**: [`https://github.com/wusuosi/ocean-acoustic-fls`](https://github.com/wusuosi/ocean-acoustic-fls)

If you find MarisSim or `ocean-acoustic-fls` useful in your research, please consider citing:

```bibtex
@misc{xiao2026marissim,
  title         = {MarisSim: A Physics-Based Simulator for Coherent Forward-Looking Sonar Imaging},
  author        = {Meng Xiao and Wenjie Lu and Yapeng Zhou and Mingkai Huang and Wenxiao Ke and Binyu Nie and Xiaohong Chen},
  year          = {2026},
  eprint        = {XXXX.XXXXX},
  archivePrefix = {arXiv},
  primaryClass  = {cs.RO},
  url           = {https://github.com/wusuosi/MarisSim}
}
```

---

## 🤝 Contributors & License

- Maintained by **wusuosi** and **shumorensheng** (Xiao Meng) at the College of Artificial Intelligence, Harbin Institute of Technology, Shenzhen.
- Released under the [MIT License](LICENSE).
