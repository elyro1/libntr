#!/usr/bin/env python3

import argparse
import os
import subprocess

def get_git_revision_short_hash(directory) -> str:
    # An unpacked subproject must not inherit the enclosing project's revision.
    if not os.path.exists(os.path.join(directory, '.git')):
        return "???"
    try:
        return subprocess.check_output(
            ['git', 'rev-parse', '--short', 'HEAD'], cwd=directory,
            stderr=subprocess.DEVNULL, encoding='ascii'
        ).strip()
    except (OSError, subprocess.CalledProcessError):
        return "???"

def generate_header(libntr_dir, project_dir):
    guard_top = '\n'.join(['#ifndef GIT_INFO_H', '#define GIT_INFO_H', str()])
    body = '#define SIM_LIBNTR_GIT_HASH "' + get_git_revision_short_hash(libntr_dir) + '"\n'
    body += '#define SIM_PROJECT_GIT_HASH "' + get_git_revision_short_hash(project_dir) + '"\n'
    guard_bottom = '\n'.join(['', '#endif // GIT_INFO_H', ''])
    return '\n'.join([guard_top, body, guard_bottom])

def main():
    args = parse_args()
    header = generate_header(args.libntr_dir, args.project_dir)
    with open(args.output, 'w') as out:
        out.write(header)


def parse_args():
    parser = argparse.ArgumentParser(description='git_info.h header generator')
    parser.add_argument('input', type=str)
    parser.add_argument('output', type=str)
    parser.add_argument('libntr_dir', type=str)
    parser.add_argument('project_dir', type=str)
    return parser.parse_args()


if __name__ == '__main__':
    main()
