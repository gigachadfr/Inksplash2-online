//go:build !unix

package main

func free(string) int64 { return -1 }
