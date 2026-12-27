# 1. A fork with commits, not a folder of patches

## Question

The changes are to the sources of the Windows port. How are they kept?

## Decision

This repository has the port's history, and each change is a commit on top of it, one for each purpose. New files of
the Windows build lie in `rattle/bootstrap/image/windows`.

## Why

A build needs one checkout, git shows each change in place, and news from upstream merge.

## Rejected

A repository of patch files beside a checkout of the port: it needs a second checkout at one exact commit, and a
patch stops applying without saying what changed.
