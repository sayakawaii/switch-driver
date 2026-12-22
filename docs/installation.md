# Install switch-driver on WSL2

The automatic package path targets **Ubuntu 22.04 LTS, amd64**, on WSL2
or Linux. Start as your normal user. The first online installation needs
Git, Ubuntu package mirrors, GitHub HTTPS and sudo for missing APT packages.
The checkout is public, so downloading and building it requires no login.
A private Fabric Lab kit, a vendor SDK and a running SONiC host are all
optional for local development.

Use the [Linux filesystem](https://learn.microsoft.com/en-us/windows/wsl/filesystems)
for faster builds. Keep the dependency cache there too. The SAI source tree
contains filenames that differ only by case.

```bash
# In Ubuntu, install Git first if it is missing.
sudo apt-get update && sudo apt-get install -y git ca-certificates
mkdir -p ~/projects
cd ~/projects
git clone https://github.com/sayakawaii/switch-driver.git
cd switch-driver
./install.sh
./sd doctor
```

### Select a profile

| Command | What it does |
|---|---|
| `./install.sh` | Build the locked SWSS and virtual SAI dependencies, the driver, exporters and tools. Run the complete CTest suite and doctor. No Docker dependency. |
| `./install.sh --lite` | Build the core, Fake backend, exporter and portable tests. This profile omits the driver executable, SWSS and VS. |
| `./install.sh --with-gh` | Add the optional GitHub CLI to the default profile. Also works with Lite or Lab. |
| `./install.sh --lab` | Add the Docker CLI/engine package if Docker is absent, containerlab if absent and a read-only lab preflight. Includes the full profile. |
| `./install.sh --dry-run --lab --with-gh` | Print the plan without installing packages, downloading software or recording a profile. |

Each successful run records the chosen profile under `build/.sd-profile`.
The default output directories are `build/wsl-full` and `build/wsl-lite`.
Use `SD_PROFILE=lite ./sd test` to select another installed profile for one
command. Use a dedicated build directory for a vendor SDK or VS bundle.
The installer refuses to reuse those CMake caches.

```bash
./sd build
./sd test
./sd doctor
bash scripts/bootstrap/run.sh test -R '^route_feedback_db$'
bash scripts/bootstrap/run.sh exec bash -c '"$SD_BUILD/switch-driver" --sai-version'
```

### Optional GitHub login via Windows

Installation does not log in, change your Git remotes or push anything.
For a missing CLI the installer verifies the official keyring digest and
configures the [signed GitHub CLI APT repository](https://github.com/cli/cli/blob/trunk/docs/install_linux.md).
An existing CLI is reused. When you want to authenticate, run the following
in WSL and leave that terminal open.

```bash
GH_BROWSER=/bin/true gh auth login --hostname github.com --web --git-protocol https
```

Copy the one-time code only to [GitHub's device page](https://github.com/login/device)
in your Windows browser. Confirm the account and application there. Return
to WSL and check `gh auth status --hostname github.com`. Setting
`GH_BROWSER` for one command suppresses a text browser inside WSL.
See the [official login options](https://cli.github.com/manual/gh_auth_login).

### Caches, isolation and troubleshooting

* [sonic.lock](../scripts/bootstrap/sonic.lock) pins swss-common, sairedis
  and its exact SAI submodule commit. The default VS build uses SAI 1.19.2.
  The team label `16.1` is provisionally mapped to public SAI 1.16.1.
  Confirm the internal release with its `saiversion.h` and SDK manifest.
  Keep matching vendor headers, SDK libraries and adapter private
  and test them together in a separate build. Run `./sd check-sai` to test
  the public 1.16.1 headers, or pass `./sd check-sai /path/to/SAI/inc`
  for headers supplied offline. This check does not load vendor libraries.
* Run `./install.sh` again after a failed download or interrupted build.
  It checks installed packages, retries downloads and verifies the hashes
  of completed stages. Change `JOBS` to limit compiler memory use, e.g.
  `JOBS=2 ./install.sh`. Installer logs are under `build/install.*.log`.
  Use `--no-test` for a build-only iteration. Run the tests before deployment.
* `SD_CACHE` defaults to `$XDG_CACHE_HOME/switch-driver` or
  `~/.cache/switch-driver`. Choose an absolute Linux path without spaces.
  To set a custom cache or `SD_BUILD`, export it before installation and
  keep the same environment for later commands.
* For an internal mirror set `SD_GIT_BASE` to the root URL containing the
  same `sonic-net` and `opencomputeproject` namespaces and locked commits.
  Git and curl respect configured HTTPS proxies. Configure the system APT
  proxy separately if sudo strips your environment. Keep credentials out of
  remote URLs and logs.
* `--no-apt` uses an already provisioned toolchain and permits fetching
  pinned Git objects. `--offline` also disables source downloads. For a
  disconnected machine provision the Ubuntu packages listed by
  `./install.sh --dry-run`, then copy the trusted cache's `src/` directory
  to the same relative location under that machine's `SD_CACHE`. It contains
  three bare Git repositories. Rebuild locally with `./install.sh --offline`.
  The compiled SWSS library embeds a machine-local Lua directory.
* Tests start Redis with a temporary private socket and TCP disabled.
  On Jammy the installer can use a private `redis-server` alias for the
  Redis tools binary, following Ubuntu's package layout. This avoids enabling
  a machine-wide Redis service. No system SONiC configuration or shared
  databases are required.
* The full profile checks IPv4 and IPv6 loopback, executable startup,
  library/header/script checksums and CLI availability. Missing dependencies
  fail the installation. There is no silent fallback to Lite.

### Lab prerequisites and limits

```bash
export KIT="$HOME/sonic-fabric-lab"
export SD_VS_BASE=docker-sonic-vs:202511
./install.sh --lab
./sd doctor --lab
```

Use a provisioned kit with an executable `labctl` and
`topology/fabric/fabric.clab.yml`. Import an approved base image into the
same Docker engine you will use for the lab. The preflight reports missing
kit, engine access and image as pending. It never loads an image, starts
a topology, adds users to groups or takes over a switch. Lab dependencies
include the [containerlab amd64 release](https://github.com/srl-labs/containerlab/releases/tag/v0.83.0)
with a pinned SHA-256 digest when containerlab is missing. Keep your existing
Docker Desktop WSL integration enabled if that is the engine you use.

An installed development environment and a deployed Fabric Lab are separate
milestones. Start with isolated Shadow comparisons before considering an
explicit replacement on a lab switch.

### Virtual SAI restart qualification

```bash
./sd warm-probe
```

The [VS probe](../tools/warm/probe.cpp) builds against the verified full
profile in a temporary directory. The first process verifies the absence
of 192.0.2.237/32, installs it with a FORWARD action to the CPU port, checks
the result and asks VS to save a warm checkpoint. A second process opens
that checkpoint with boot type 1 and a new private Redis instance. It checks
the route and target using SAI GET before any route replay, removes the route,
then verifies deletion. Cleanup removes the temporary checkpoint and executable.

This qualifies the VS checkpoint and readback path only. It does not run the
driver's reconciliation loop, preserve live traffic, validate a vendor ASIC,
or measure packet loss during a reboot. WSL kernels without MACsec may print
RTNETLINK warnings from the VS read-only `ip macsec show` check.
