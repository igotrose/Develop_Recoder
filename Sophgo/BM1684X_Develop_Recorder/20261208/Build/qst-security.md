# QST hardened image

This is an opt-in software policy on the existing QST profile. It does not
change ZX, JD or standard QST, and does not enable the DDR-3600 test. Use SD
full flashing for the first acceptance run; the legacy online updater is outside
this change. This profile is not a statement of compliance with a security standard.

## Selected policy

* SSH listens only on TCP 58222 and permits only `linaro`. Password and public-key
  authentication are available. Root SSH, empty passwords, SSH forwarding and
  X11 forwarding are disabled.
* Root has an externally supplied password for the serial console. Linaro has a
  different password and full sudo administration with authentication required.
  This remains an administrator account, not a restricted business user.
* Vendor `admin` is locked/expired. Linaro is removed from docker, lxd, disk and
  shadow groups. The SDK first-boot script will not add it back to docker.
  Docker can still be managed by root or authenticated sudo. Business programs
  needing privileged operations must use reviewed system services; no blanket
  passwordless sudo exception is introduced.
* Fail2ban protects SSH using the system journal and iptables-multiport: five
  failures in ten minutes cause a one-hour ban. Only loopback is whitelisted;
  the build operator's address is not permanently trusted. This is not a default
  deny firewall; do not apply generic firewall rules without reviewing QST
  application and container network requirements.
* QST's existing Web-disable policy and its UI asset are retained. All inherited
  authorized_keys and SSH host keys are removed from the new image. Each device
  generates its host keys before SSH starts. Key fingerprints must be verified
  and recorded by deployment operations.
* This profile manages sshd_config with an explicit Include of
  `/etc/ssh/sshd_config.d/depth-security.conf`, which contains the sole SSH Port.
  Fail2ban uses `/etc/fail2ban/jail.local`. These are actual effective policies
  compatible with the original customer checker. Sudoers is managed without
  inherited sudo drop-ins; ssh.socket is masked, and other inherited SSH
  fragments/fail2ban local overrides are removed from the new image.
  Additional policy exceptions require explicit review.

## Credentials and build

Run from the v26 SDK root, inside the existing build container. This creates a
private file outside the SDK, prompts twice for each password, and stores only
salted SHA-512 crypt hashes. No example/default production password is provided.

```bash
python3 bootloader-arm64/scripts/qst_credentials.py create /run/qst-security.credentials
export CHIP=bm1684 DEBUG=0 DISTRO=focal PRODUCT=
export SDK_PROFILE=qst SDK_SECURITY=hardened SDK_JOBS=8
export SDK_SECURITY_CREDENTIALS_FILE=/run/qst-security.credentials
source bootloader-arm64/scripts/envsetup.sh
build_bsp_without_package
```

Passwords created by the helper must be distinct and at least 12 characters.
An existing credentials file may also be mounted read-only into the container;
it must be private (0600/0400), outside the SDK, and contain exactly:

```text
LINARO_PASSWORD_HASH=<unquoted SHA-512 crypt hash>
ROOT_PASSWORD_HASH=<different unquoted SHA-512 crypt hash>
```

Never put this file in Git, BSP DEBs, rootfs overlays or release directories.
The temporary chroot copy is deleted on success/failure. The final rootfs
necessarily contains the hashes in `/etc/shadow`; protect release images too.
The helper rejects vendor/default/empty passwords during rootfs configuration.
Container `--rm` removes a credentials file created in `/run` when it exits;
mount a separately controlled file if the same credentials must be reused.

Place matching libsophon runtime/development and FFmpeg/OpenCV DEBs in:

```text
install/.work/soc_bm1684/qst-hardened/bsp-debs/
```

Then run `build_package`. The current workflow uses the original vendor prebuilt
libsophon packages. Libsophon is not rebuilt by `build_bsp_without_package` or
`build_package`. Prebuilt packages must have modules compatible with the kernel.

Output, kernel, U-Boot, TF-A, ramdisk and optional libsophon build trees use
`qst-hardened`, so standard QST artifacts cannot silently overwrite them.
`SDK_PROFILE=qst SDK_SECURITY=standard` restores the normal QST selection;
re-source envsetup.sh after switching. Use a fresh shell when switching distro
or product. Hardened currently supports only QST + focal + empty PRODUCT.

## Build-time installation and offline dependencies

Security policy is applied to the complete image, not shipped as replacements
for distro-owned files in the BSP rootfs DEB. Installing that DEB alone is not
a way to harden an existing device.

Final hardening runs inside the new ARM64 rootfs after BSP, customer packages
and product overlays have been installed. It installs fail2ban, python3-systemd
and iptables during image creation, not at first boot; DNS settings are unchanged.
Package versions are recorded in `/etc/sophon-security-packages`. Installation
errors abort packaging. The hook temporarily blocks service startup via
policy-rc.d, restores any previous policy on exit, and only enables units offline.

The default build can use the rootfs's Ubuntu apt repositories. For an offline
build set `SDK_SECURITY_DEB_DIR` to a directory containing ARM64/all DEBs for
these packages and all missing dependencies. They are installed with dpkg and
verified without contacting repositories. Supplying an incomplete set fails.
Firmware package repositories/updates must be maintained separately; changing
the SSH port does not fix software vulnerabilities.

## Validation and first deployment

Safe host checks (no firmware compilation, chroot, remote login, service changes
or firewall modifications):

```bash
python3 bootloader-arm64/scripts/tests/test_product_profiles.py
python3 bootloader-arm64/scripts/tests/test_qst_security.py
```

After full SD flashing, keep the serial console connected. Before SSH starts,
qst-security-init generates missing host keys and validates the configured policy.
SSH is held down if that validation fails. It never resets passwords on reboot.

On the board run:

```bash
sudo /usr/sbin/qst-security-check
systemctl status qst-security-init.service ssh.service fail2ban.service --no-pager -l
```

For remote validation, independently verify the device host-key fingerprint and
record it for `[device-address]:58222` in your management machine's known_hosts.
Then run `bash bootloader-arm64/scripts/check_qst_security.sh device-address`.
It requires normal SSH and sudo authentication and preserves host identity checks.
It does not repeatedly try old/default passwords or automatically trust a new key.
The customer-supplied scripts under the SDK's `customers/` directory are reference
and acceptance inputs; this feature does not ship or automatically execute them.

Target acceptance is still required: linaro password login on 58222, rejection of
22 and root SSH, authenticated sudo, root serial login, unique host keys across
devices, and persistence after reboot. Check QST HDMI/UI, business startup,
TPU/video workloads and Docker-dependent operations for permission regressions.
Confirm the firewall backend really enforces fail2ban bans from a separate test
client with serial recovery available; a jail reporting active is insufficient.
Unban the controlled test client from serial with `fail2ban-client set sshd unbanip
<test-client-address>`. Do not use a production management connection for lockout
testing. These physical tests are not performed by the host test suite.

## Customer checker compatibility (policy version 2)

Use the customer's unmodified `check-security.sh` for contractual acceptance.
The firmware supplies the exact active configuration files it reads: jail.local
with port/ignoreip, and depth-security.conf with Port 58222. The firmware-level
qst-security-check remains a complementary runtime check. The customer checker
uses preset credentials; if your injected passwords differ, pass LINARO_PASS
(and ROOT_PASS where required) as environment variables as the script documents.
Do not change firmware passwords to satisfy a hardcoded example in a checker.

For an existing version-1 image build, keep the same QST hardened selection and
matching DEBs, provide the external credentials file again, and run build_package.
No kernel, bootloader or libsophon recompilation is required by this layout-only
change. Full SD flashing plus the original external checker is still required.

## Build download speed

Set `SDK_SECURITY_APT_MIRROR` to a reachable Ubuntu Ports mirror URL before
`build_package`, for example `https://mirrors.tuna.tsinghua.edu.cn/ubuntu-ports`.
Only the hardening build uses this mirror, including focal-security; released
APT sources and DNS remain unchanged. Translation index downloads are disabled.
A successful online installation saves the downloaded dependency DEBs under
`$OUTPUT_DIR/security-debs-cache/$DISTRO_MD5/`. Later builds reuse that complete
set offline. Explicit SDK_SECURITY_DEB_DIR takes priority. To intentionally
refresh package versions, move the corresponding cache directory aside and
build online again. Incomplete/failed installations are not marked reusable.
The cache contains dependency DEBs only, never credentials.
