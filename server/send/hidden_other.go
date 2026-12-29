//go:build !windows

package send

import "os/exec"

func hidden(*exec.Cmd) {}
