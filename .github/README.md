# EdgeHop

One mouse and keyboard for your Mac and your Windows PC. Push the pointer off the edge of one screen and it carries on onto the other, with your keyboard and clipboard. A liquid-glass ripple marks the spot where it lands.

EdgeHop is a customized build of [Deskflow](https://github.com/deskflow/deskflow), the free and open-source keyboard and mouse sharing app. It keeps Deskflow's engine and TLS encryption and adds:

- **Auto-pairing.** The computers find each other on your network, and you pair them once with a short code. You never type IP addresses or approve security fingerprints, and EdgeHop finds the other computer again if its IP address changes.
- **Simple two-computer setup.** You only answer "where is the other computer?" (left, right, above or below). The Deskflow screen grid is still there under **Advanced**.
- **Sensible defaults.** ⌘ and Ctrl are swapped between Mac and PC, EdgeHop starts at login and connects automatically, the clipboard is shared, and the pointer doesn't cross while you're holding a mouse button.
- **Liquid-glass crossing.** The screen edge resists for a moment like thick goo while a rainbow glass membrane stretches under the cursor. Then it snaps, the cursor pops out on the other screen inside a glass bubble that trails it on a strand of goo, wobbles and bursts into an iridescent ring. You can turn it off.
- **EdgeHop branding.** It has its own name, icons and installers, and doesn't conflict with a Deskflow install.

## Download

Every change pushed to `master` is built by GitHub Actions and published on the **[Latest EdgeHop build](../../releases/tag/latest)** release:

| Computer | File |
|---|---|
| Windows PC | `EdgeHop-…-win-x64.msi` |
| Mac with Apple silicon (M1 or newer) | `EdgeHop-…-macos-arm64.dmg` |
| Intel Mac | `EdgeHop-…-macos-x86_64.dmg` |

## Setup

1. **Install on both computers.**
   - **Windows:** run the `.msi` file. If SmartScreen warns you, click **More info → Run anyway**. If Windows asks for the Microsoft Visual C++ Redistributable, install [`vc_redist.x64.exe`](https://aka.ms/vc14/vc_redist.x64.exe) first.
   - **Mac:** open the `.dmg` and drag EdgeHop into Applications. These builds aren't notarized by Apple, so the first time you open EdgeHop, macOS will refuse. Go to **System Settings → Privacy & Security**, scroll down and click **Open Anyway**. When asked, allow EdgeHop under **Accessibility** and **Local Network**.
2. **On the computer whose keyboard and mouse you'll use,** choose **Use this computer's keyboard and mouse**. The EdgeHop panel shows a pairing code. Choose where the other computer sits.
3. **On the other computer,** choose **Use another computer's mouse and keyboard**. EdgeHop finds the first computer. Type the code and click **Pair**.

That's it. From now on EdgeHop starts quietly at login and reconnects on its own.

## How pairing works

The computer you control from uses UDP port 24802 for discovery and pairing. The computers prove they know the same code with HMAC-SHA256 over a transcript of both TLS certificate fingerprints. Each one then trusts the other's certificate. After that, everything goes over Deskflow's normal TLS connection on TCP port 24800. Repeated wrong codes temporarily lock pairing.

## License

EdgeHop is free software under the GNU General Public License v2 (with the OpenSSL exception), the same as Deskflow. Deskflow's copyright notices are kept in the app's About box and in the source. The full source code is this repository. See [LICENSE](../LICENSE).
