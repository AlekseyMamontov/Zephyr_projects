
<img width="100" alt="image" src="https://github.com/user-attachments/assets/69768d47-b192-412c-893a-4febf721b5d3" />

# Zephyr RTOS Projects

A collection of standalone projects, drivers, and firmware examples for STM32 microcontrollers built on **Zephyr RTOS**. Each folder in this repository is a self-contained application (including its own `CMakeLists.txt`, `prj.conf`, `src/`, and local `boards/` definitions if required) that can be built independently using `west`.

## Projects List

| Project | Description | Target Board / MCU |
| :--- | :--- | :--- |
| [`app_panel`](./app_panel) | TFT display panel application | `can_tft_panel` (STM32F072) |
| [`usbcanfd_linl`](./app_cannectivity_lin) | usbcanfd_lin adapters | `usbcanfd_lin` (STM32G4xx) |



## Setting Up the Zephyr Environment (Ubuntu 24.04)

If you do not have the Zephyr toolchain installed yet, follow these steps to set up the build environment on Ubuntu:

### 1. Install System Dependencies

Update your system and install the required packages:

```bash
sudo apt update
sudo apt install -y --no-install-recommends git cmake ninja-build gperf \
  ccache dfu-util device-tree-compiler wget python3-dev python3-pip \
  python3-setuptools python3-tk python3-wheel xz-utils file make gcc \
  gcc-multilib g++-multilib libsdl2-dev libmagic1 python3-venv
```

### 2. Create a Python Virtual Environment and Install `west`

It is recommended to isolate Python dependencies inside a virtual environment:

```bash
python3 -m venv ~/zephyrproject/.venv
source ~/zephyrproject/.venv/bin/activate
pip install west
```

### 3. Initialize Zephyr Workspace and Install SDK

Download the Zephyr source code, install Python requirements, and fetch the Zephyr SDK (compiler toolchain):

```bash
west init ~/zephyrproject
cd ~/zephyrproject
west update
west zephyr-export
west packages pip --install
west sdk install
```

> **Note:** Whenever you open a new terminal session to build a project, make sure to activate the virtual environment first:
>
> ```bash
> source ~/zephyrproject/.venv/bin/activate
> ```

## Building and Flashing a Project

1. Clone this repository anywhere on your system:

   ```bash
   git clone https://github.com/AlekseyMamontov/Zephyr-projects.git
   cd Zephyr-projects
   ```

2. Run `west build` from the repository root specifying the target board and project folder (for example, `app_panel`):

   ```bash
   west build -p -b can_tft_panel app_panel
   ```

   *(If the project includes custom board definitions inside its own `boards/` folder, `west` will detect them automatically).*

3. Flash the compiled firmware to the microcontroller:

   ```bash
   west flash
   ```
