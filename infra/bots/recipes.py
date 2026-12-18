#!/bin/sh
# Copyright 2019 The LUCI Authors
# Use of this source code is governed under the Apache License, Version 2.0
# that can be found in the LICENSE file.

# We want to run python in unbuffered mode; however shebangs on linux grab the
# entire rest of the shebang line as a single argument, leading to errors like:
#
#   /usr/bin/env: 'python3 -u': No such file or directory
#
# This little shell hack is a triple-quoted noop in python, but in sh it
# evaluates to re-exec'ing this script in unbuffered mode.
# pylint: disable=pointless-string-statement
''''exec python3 -u -- "$0" ${1+"$@"} # '''
"""Bootstrap script to clone and forward to the recipe engine tool.

*******************
** DO NOT MODIFY **
*******************

This is a copy of https://chromium.googlesource.com/infra/luci/recipes-py/+/main/recipes.py.
To fix bugs, fix in the googlesource repo then run the autoroller.
"""

# pylint: disable=wrong-import-position
import argparse
import contextlib
import errno
import json
import logging
import os
import shutil
import subprocess
import sys
import time
import urllib.parse as urlparse
from collections import namedtuple

if sys.platform == 'win32':
  import msvcrt

  def _flock(fd):
    try:
      os.lseek(fd, 0, os.SEEK_SET)
      msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
      return True
    except OSError as exc:
      if exc.errno != errno.EACCES:
        raise
      return False

  def _funlock(fd):
    os.lseek(fd, 0, os.SEEK_SET)
    msvcrt.locking(fd, msvcrt.LK_UNLCK, 1)

else:
  import fcntl

  _LOCK_RETRY_ERRNOS = (
      errno.EAGAIN,
      getattr(errno, 'EWOULDBLOCK', errno.EAGAIN),
  )

  def _flock(fd):
    try:
      fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
      return True
    except OSError as exc:
      if exc.errno not in _LOCK_RETRY_ERRNOS:
        raise
      return False

  def _funlock(fd):
    fcntl.flock(fd, fcntl.LOCK_UN)


# The dependency entry for the recipe_engine in the client repo's recipes.cfg
#
# url (str) - the url to the engine repo we want to use.
# revision (str) - the git revision for the engine to get.
# branch (str) - the branch to fetch for the engine as an absolute ref (e.g.
#   refs/heads/main)
EngineDep = namedtuple('EngineDep', 'url revision branch')


class MalformedRecipesCfg(Exception):

  def __init__(self, msg, path):
    full_message = f'malformed recipes.cfg: {msg}: {path!r}'
    super().__init__(full_message)


def parse(repo_root, recipes_cfg_path):
  """Parse is a lightweight a recipes.cfg file parser.

  Args:
    repo_root (str) - native path to the root of the repo we're trying to run
      recipes for.
    recipes_cfg_path (str) - native path to the recipes.cfg file to process.

  Returns (as tuple):
    engine_dep (EngineDep|None): The recipe_engine dependency, or None, if the
      current repo IS the recipe_engine.
    recipes_path (str) - native path to where the recipes live inside of the
      current repo (i.e. the folder containing `recipes/` and/or
      `recipe_modules`)
  """
  with open(recipes_cfg_path, 'r', encoding='utf-8') as file:
    recipes_cfg = json.load(file)

  try:
    if (version := recipes_cfg['api_version']) != 2:
      raise MalformedRecipesCfg(f'unknown version {version}', recipes_cfg_path)

    # If we're running ./recipes.py from the recipe_engine repo itself, then
    # return None to signal that there's no EngineDep.
    repo_name = recipes_cfg.get('repo_name')
    if not repo_name:
      repo_name = recipes_cfg['project_id']
    if repo_name == 'recipe_engine':
      return None, recipes_cfg.get('recipes_path', '')

    engine = recipes_cfg['deps']['recipe_engine']

    if 'url' not in engine:
      raise MalformedRecipesCfg(
          'Required field "url" in dependency "recipe_engine" not found',
          recipes_cfg_path)

    engine.setdefault('revision', '')
    engine.setdefault('branch', 'refs/heads/main')
    recipes_path = recipes_cfg.get('recipes_path', '')

    # TODO(iannucci): only support absolute refs
    if not engine['branch'].startswith('refs/'):
      engine['branch'] = 'refs/heads/' + engine['branch']

    recipes_path = os.path.join(repo_root,
                                recipes_path.replace('/', os.path.sep))
    return EngineDep(**engine), recipes_path
  except KeyError as ex:
    raise MalformedRecipesCfg(str(ex), recipes_cfg_path) from ex


IS_WIN = sys.platform.startswith(('win', 'cygwin'))

_BAT = '.bat' if IS_WIN else ''
GIT = 'git' + _BAT
CIPD = 'cipd' + _BAT
REQUIRED_BINARIES = {GIT, CIPD}


def _is_executable(path):
  return os.path.isfile(path) and os.access(path, os.X_OK)


def _subprocess_call(argv, **kwargs):
  logging.info('Running %r', argv)
  return subprocess.call(argv, **kwargs)


def _git_check_call(argv, **kwargs):
  argv = [GIT] + argv
  logging.info('Running %r', argv)
  subprocess.check_call(argv, **kwargs)


def _git_output(argv, **kwargs):
  argv = [GIT] + argv
  logging.info('Running %r', argv)
  return subprocess.check_output(argv, **kwargs)


def parse_args(argv):
  """This extracts a subset of the arguments that this bootstrap script cares
  about. Currently this consists of:
    * an override for the recipe engine in the form of `-O recipe_engine=/path`
    * the --package option.
  """
  override_prefix = 'recipe_engine='

  parser = argparse.ArgumentParser(add_help=False)
  parser.add_argument('-O', '--project-override', action='append')
  parser.add_argument('--package', type=os.path.abspath)
  args, _ = parser.parse_known_args(argv)
  for override in args.project_override or ():
    if override.startswith(override_prefix):
      return override[len(override_prefix):], args.package
  return None, args.package


@contextlib.contextmanager
def _repo_lock(repo_path):
  """Acquires an exclusive advisory file lock for repo_path.

  Must stay in sync with `repo_lock` in `recipe_engine/internal/fetch.py`
  (especially the `<abspath(path)>.lock` path convention) so standalone
  `recipes.py` and `GitBackend` serialize `recipe_engine` checkouts.
  """
  lock_path = os.path.abspath(repo_path) + '.lock'
  os.makedirs(os.path.dirname(lock_path), exist_ok=True)
  fd = os.open(lock_path, os.O_CREAT | os.O_RDWR, 0o666)
  try:
    if not _flock(fd):
      logging.warning('Waiting for lock %s', lock_path)
      time.sleep(0.1)
      while not _flock(fd):
        time.sleep(0.1)
    try:
      yield
    finally:
      _funlock(fd)
  finally:
    os.close(fd)


def checkout_engine(engine_path, repo_root, recipes_cfg_path):
  """Checks out the recipe_engine repo pinned in recipes.cfg.

  Returns the path to the recipe engine repo.
  """
  dep, recipes_path = parse(repo_root, recipes_cfg_path)
  if dep is None:
    # we're running from the engine repo already!
    return os.path.join(repo_root, recipes_path)

  url = dep.url

  if not engine_path and url.startswith('file://'):
    engine_path = urlparse.urlparse(url).path

  if not engine_path:
    revision = dep.revision
    branch = dep.branch

    # Ensure that we have the recipe engine cloned.
    engine_path = os.path.join(recipes_path, '.recipe_deps', 'recipe_engine')

    with _repo_lock(engine_path):
      # Note: this logic mirrors the logic in recipe_engine/fetch.py
      _git_check_call(['init', engine_path], stdout=subprocess.DEVNULL)

      try:
        _git_check_call(['rev-parse', '--verify', f'{revision}^{{commit}}'],
                        cwd=engine_path,
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL)
      except subprocess.CalledProcessError:
        fetched = False
        if revision:
          try:
            _git_check_call(['fetch', '--quiet', '--depth=1', url, revision],
                            cwd=engine_path,
                            stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)
            fetched = True
          except subprocess.CalledProcessError:
            pass
        if not fetched:
          fetch_args = ['fetch', '--quiet']
          if os.path.isfile(os.path.join(engine_path, '.git', 'shallow')):
            fetch_args.append('--unshallow')
          fetch_args.extend([url, branch])
          _git_check_call(
              fetch_args, cwd=engine_path, stdout=subprocess.DEVNULL)

      try:
        _git_check_call(['diff', '--quiet', revision], cwd=engine_path)
      except subprocess.CalledProcessError:
        index_lock = os.path.join(engine_path, '.git', 'index.lock')
        try:
          os.remove(index_lock)
        except OSError as exc:
          if exc.errno != errno.ENOENT:
            logging.warning('failed to remove %r, reset will fail: %s',
                            index_lock, exc)
        _git_check_call(['reset', '-q', '--hard', revision], cwd=engine_path)
        # If the engine has refactored/moved modules we need to clean all .pyc
        # files and untracked directories or things will get squirrely.
        _git_check_call(['clean', '-qxdf'], cwd=engine_path)

  return engine_path


def main():
  for required_binary in REQUIRED_BINARIES:
    if not shutil.which(required_binary):
      return f'Required binary is not found on PATH: {required_binary}'

  if '--verbose' in sys.argv:
    logging.getLogger().setLevel(logging.INFO)

  args = sys.argv[1:]
  engine_override, recipes_cfg_path = parse_args(args)

  if recipes_cfg_path:
    # calculate repo_root from recipes_cfg_path
    repo_root = os.path.dirname(
        os.path.dirname(os.path.dirname(recipes_cfg_path)))
  else:
    # find repo_root with git and calculate recipes_cfg_path
    repo_root = (
        _git_output(['rev-parse', '--show-toplevel'],
                    cwd=os.path.abspath(os.path.dirname(__file__))).strip())
    repo_root = os.path.abspath(repo_root).decode()
    recipes_cfg_path = os.path.join(repo_root, 'infra', 'config', 'recipes.cfg')
    args = ['--package', recipes_cfg_path] + args
  engine_path = checkout_engine(engine_override, repo_root, recipes_cfg_path)

  vpython = 'vpython3' + _BAT
  if not shutil.which(vpython):
    return f'Required binary is not found on PATH: {vpython}'

  # We overwrite PYTHONPATH here on purpose; We don't want any conflicting
  # environmental path leaking through into the recipe_engine which manages its
  # environment entirely via vpython.
  os.environ['PYTHONPATH'] = engine_path

  spec = 'vpython.toml'
  debugger = os.environ.get('RECIPE_DEBUGGER', '')
  if debugger.startswith('pycharm'):
    spec = 'pycharm.vpython.toml'
  elif debugger.startswith('vscode'):
    spec = 'vscode.vpython.toml'

  spec_path = os.path.join(engine_path, spec)
  if not os.path.exists(spec_path):
    spec = '.vpython3'
    if debugger.startswith('pycharm'):
      spec = '.pycharm.vpython3'
    elif debugger.startswith('vscode'):
      spec = '.vscode.vpython3'
    spec_path = os.path.join(engine_path, spec)

  argv = ([
      vpython,
      '-vpython-spec',
      spec_path,
      '-u',
      os.path.join(engine_path, 'recipe_engine', 'main.py'),
  ] + args)

  if IS_WIN:
    # No real 'exec' on windows; set these signals to ignore so that they
    # propagate to our children but we still wait for the child process to quit.
    import signal  # pylint: disable=import-outside-toplevel
    signal.signal(signal.SIGBREAK, signal.SIG_IGN)  # pylint: disable=no-member
    signal.signal(signal.SIGINT, signal.SIG_IGN)
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    return _subprocess_call(argv)

  os.execvp(argv[0], argv)
  return -1  # should never occur


if __name__ == '__main__':
  sys.exit(main())
