# TailRemote — Future work

## Read-only sessions and self-connection protection (deferred)

During a macOS test, opening the host's own viewer on its captured desktop produced an infinite mirror and a mouse-input feedback loop. Closing the viewer with the browser keyboard shortcut recovered control. The current implementation is usable; this item is intentionally deferred.

- [ ] Start every new viewer session in read-only mode. Require a deliberate **Enable Control** action before sending or applying keyboard and mouse events. Exiting control mode, disconnecting or losing the session must release any held input state.
- [ ] Enforce the control state on the host as well as in the viewer; an untrusted client must not be able to send input before enabling control.
- [ ] Consider forcing confirmed self-connections to remain read-only. Determine local origin at the host, using the actual peer address and local interfaces (including loopback); proxies, VPNs and address translation can make detection ambiguous. Do not rely on address matching as the sole protection or use it as authentication.
- [ ] Provide a clear control-mode indicator and a keyboard-accessible escape/disable action that works without the mouse. Test same-display connections, remote connections, reconnects and concurrent viewers.

No implementation change is included with this note.
