// SPDX-License-Identifier: MIT
workspace "Synapse Background" "C4 model for synapse-background (0.1.0-alpha.2, e9c27cb)" {

    model {
        operator = person "Desktop Operator / Session Manager" "Invokes synapse-background in isolated tests or manages the single-owner background service."
        themeAuthority = softwareSystem "Synapse Theme State" "Writes canonical wallpaper symlink ($XDG_STATE_HOME/synapse/current/background) and typed palette ($XDG_CONFIG_HOME/synapse/theme.conf)." "External"
        compositor = softwareSystem "Wayland Compositor (Hyprland / wlroots)" "Provides wl_compositor, wl_shm, wl_output, zwlr_layer_shell_v1, wp_viewporter, wp_fractional_scale_manager_v1, and zxdg_output_manager_v1." "External"
        quickshell = softwareSystem "Quickshell Desktop Shell" "Owns bars, panels, and overlays. Must not hold a competing background surface on any output owned by synapse-background." "External"
        coreLib = softwareSystem "libsynapse-core" "Released first-party C11 shared library providing bounded file reads, XDG directory resolution, string trimming, and RFC JSON escaping." "External"
        pixbuf = softwareSystem "GDK-Pixbuf (gdk-pixbuf-2.0)" "System image codec library invoked only inside the bounded child decoder or --check path." "External"
        kernel = softwareSystem "Linux Kernel & VFS" "Provides memfd_create, mmap/mprotect/munmap, fork/pipe2/waitpid, signalfd, inotify, poll, and realpath/stat." "External"

        synapseBackground = softwareSystem "synapse-background" "Experimental zero-GPU C17 static-wallpaper daemon rendering one wl_shm XRGB8888 buffer per output." {
            cliRuntime = container "CLI, Event Loop & Theme Watcher" "src/main.c — C17" "Parses deterministic en_US CLI options, validates flags, runs --check, multiplexes Wayland/signalfd/inotify via poll(2), and coordinates atomic staged theme reloads."
            waylandEngine = container "Wayland Layer & Output Engine" "src/main.c + wayland-scanner glue — C17" "Binds required globals, tracks up to 16 outputs and hotplug, resolves output names via xdg-output, manages background layer surfaces, viewports, fractional scale, and max 3 wl_shm buffers per output."
            decodeWorker = container "Forked Decode & Buffer Builder" "src/main.c (decode_in_child, buffer_create) — C17" "Allocates memfd_create SHM backing, forks a 10 s-bounded worker to decode and flatten into the shared mapping, mprotects read-only, creates wl_buffer, and unmaps client pages."
            imageModule = container "Bounded Image Planner & Renderer" "src/image.c, src/image.h — C17" "Canonicalizes regular files (<= 64 MiB), inspects headers (<= 16,384 px/side, <= 32 MP), plans centered PreserveAspectCrop, parses #RRGGBB, and renders XRGB8888 via gdk-pixbuf."
        }

        // System Context relationships
        operator -> synapseBackground "Launches via direct argv (--wallpaper, --follow-theme, --check, --output, --format json)"
        synapseBackground -> compositor "Attaches background layer surfaces and XRGB8888 wl_shm buffers" "Wayland UNIX socket"
        synapseBackground -> themeAuthority "Observes symlink events and reads background + theme.conf" "inotify + POSIX VFS (read-only)"
        synapseBackground -> coreLib "Calls synapse_xdg_*, synapse_read_file, synapse_trim, synapse_json_string" "C ABI (libsynapse-core)"
        synapseBackground -> pixbuf "Inspects image dimensions and decodes scaled RGBA/RGB pixels" "C ABI (libgdk_pixbuf-2.0)"
        synapseBackground -> kernel "Allocates memfd SHM, forks worker, polls signals/inotify" "Linux syscalls"
        quickshell -> compositor "Renders bars, panels, overlays (non-overlapping wallpaper ownership)" "Wayland UNIX socket"

        // Container relationships
        operator -> cliRuntime "Provides argv, env (XDG_*, WAYLAND_DISPLAY), and SIGINT/SIGTERM"
        cliRuntime -> imageModule "Runs offline --check validation and startup path canonicalization"
        cliRuntime -> waylandEngine "Initializes compositor connection, output setup, and atomic theme reloads"
        cliRuntime -> themeAuthority "Watches $XDG_STATE_HOME/synapse/current and reads theme.conf"
        cliRuntime -> coreLib "Resolves XDG paths, reads theme.conf (<= 64 KiB), escapes JSON"
        waylandEngine -> compositor "Binds globals, configures layer surfaces, sets viewport, commits wl_buffer"
        waylandEngine -> decodeWorker "Requests new XRGB8888 wl_buffer on configure, scale change, or reload"
        decodeWorker -> imageModule "Calls sb_inspect_image, sb_plan_crop, sb_render_image inside forked child"
        decodeWorker -> kernel "memfd_create, mmap, fork/pipe2, poll(10s), mprotect(PROT_READ), munmap"
        imageModule -> pixbuf "gdk_pixbuf_get_file_info, gdk_pixbuf_new_from_file_at_scale"
        imageModule -> kernel "realpath, stat (S_ISREG, <= 64 MiB)"

        // Deployment model
        deploymentEnvironment "IsolatedQualification" {
            hostNode = deploymentNode "Linux x86-64 Host (Arch / Synapse Qualification)" "x86-64-baseline (-march=x86-64), hardened PIE binary" {
                userSession = deploymentNode "Wayland Session (Nested Compositor or Guarded Target)" "User UID, XDG_RUNTIME_DIR, no root/setuid" {
                    bgProc = containerInstance cliRuntime
                    wlProc = containerInstance waylandEngine
                    workerProc = containerInstance decodeWorker
                    imgLib = containerInstance imageModule
                }
                compositorNode = deploymentNode "Wayland Compositor Process" "Hyprland / wlroots nested or live compositor" {
                    compInstance = softwareSystemInstance compositor
                    qsInstance = softwareSystemInstance quickshell
                }
                stateNode = deploymentNode "User XDG State & Config Storage" "$XDG_STATE_HOME/synapse/current & $XDG_CONFIG_HOME/synapse" {
                    themeInstance = softwareSystemInstance themeAuthority
                }
            }
        }
    }

    views {
        systemContext synapseBackground "SystemContext" "System context of synapse-background." {
            include *
            autolayout lr
        }

        container synapseBackground "Containers" "Internal building blocks of synapse-background." {
            include *
            autolayout lr
        }

        dynamic synapseBackground "RuntimeReload" "Theme-following reload and forked wl_shm buffer commit path." {
            themeAuthority -> cliRuntime "1. Atomic symlink update on $XDG_STATE_HOME/synapse/current/background"
            cliRuntime -> coreLib "2. Resolve XDG paths and read theme.conf (<= 64 KiB)"
            cliRuntime -> imageModule "3. Canonicalize regular file (<= 64 MiB) and validate #RRGGBB"
            cliRuntime -> waylandEngine "4. Stage per-output buffers for all active selected outputs"
            waylandEngine -> decodeWorker "5. Create memfd SHM and fork child decoder (10 s timeout)"
            decodeWorker -> imageModule "6. Inspect (<= 32 MP), plan PreserveAspectCrop, render XRGB8888"
            decodeWorker -> compositor "7. Seal PROT_READ, create wl_buffer, munmap client pages"
            waylandEngine -> compositor "8. Commit all staged buffers atomically or roll back on error"
            autolayout lr
        }

        deployment synapseBackground "IsolatedQualification" "Deployment" "Deployment topology for isolated and nested-compositor qualification." {
            include *
            autolayout lr
        }

        styles {
            element "Person" {
                shape Person
                background #0f4c81
                color #ffffff
            }
            element "Software System" {
                background #1f6fb2
                color #ffffff
            }
            element "External" {
                background #64748b
                color #ffffff
            }
            element "Container" {
                background #1f6fb2
                color #ffffff
            }
        }
    }
}
