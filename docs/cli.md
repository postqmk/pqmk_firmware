# QMK CLI {#qmk-cli}

::: tip PQMK
In PQMK, the command is `pqmk`, from the [PQMK CLI](https://github.com/postqmk/pqmk_cli). It takes the same subcommands as `qmk` described here, but keeps its own config file (`~/.config/pqmk/pqmk.ini`) and reads `PQMK_HOME` and `PQMK_USERSPACE` instead of `QMK_HOME` and `QMK_USERSPACE`, so it can be installed next to `qmk`. Its `setup` and `clone` default to `postqmk/pqmk`.
:::

## Overview {#overview}

The QMK CLI (command line interface) makes building and working with QMK keyboards easier. We have provided a number of commands to simplify and streamline tasks such as obtaining and compiling the QMK firmware, creating keymaps, and more.

### Installation {#installation}

The recommended way to install the QMK CLI and all necessary dependencies (toolchains, flashing utilities, udev rules on Linux) is to use the bootstrapper script:

```
curl -fsSL https://install.qmk.fm | sh
```

For more options, run:

```
curl -fsSL https://install.qmk.fm | sh -s -- --help
```

For detailed setup instructions, see [Setting Up Your QMK Environment](newbs_getting_started#set-up-your-environment).
