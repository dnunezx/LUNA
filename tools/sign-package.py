#!/usr/bin/env python3
"""Sign a LUNA ZIP or verify it against an independently trusted PEM public key."""

import argparse
import getpass
import os
import sys
from pathlib import Path

try:
    from cryptography.exceptions import InvalidSignature, UnsupportedAlgorithm
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric.ed25519 import (
        Ed25519PrivateKey, Ed25519PublicKey,
    )
except ImportError:
    sys.exit("Package signing requires the Python cryptography package.")


def read_public(path):
    key = serialization.load_pem_public_key(path.read_bytes())
    if not isinstance(key, Ed25519PublicKey):
        raise ValueError("Expected an Ed25519 public key.")
    return key


def release_keys():
    # Key paths are supplied by the release operator, never by the downloaded ZIP.
    private_path = Path(os.environ["LUNA_RELEASE_PRIVATE_KEY"]).resolve(strict=True)
    if Path(__file__).resolve().parents[1] in private_path.parents:
        raise ValueError("Store the private release key outside the LUNA workspace.")
    public = read_public(Path(os.environ["LUNA_RELEASE_PUBLIC_KEY"]))
    data = private_path.read_bytes()
    password = None
    if b"BEGIN ENCRYPTED PRIVATE KEY" in data:
        if not sys.stdin.isatty():
            raise ValueError("Encrypted release keys require an interactive terminal.")
        password = getpass.getpass("Release key passphrase: ").encode()
    private = serialization.load_pem_private_key(data, password)
    if not isinstance(private, Ed25519PrivateKey):
        raise ValueError("Expected an Ed25519 private key.")
    if private.public_key() != public:
        raise ValueError("Release key does not match the trusted public key.")
    return private, public


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    for action in ("sign-release", "sign-test", "verify"):
        command = commands.add_parser(action)
        command.add_argument("archive", type=Path)
        command.add_argument("signature", type=Path)
        if action != "sign-release":
            command.add_argument("public_key", type=Path)
    args = parser.parse_args()
    if args.action == "verify":
        read_public(args.public_key).verify(args.signature.read_bytes(), args.archive.read_bytes())
        print("Verified the ZIP signature using the supplied public key.")
        return
    if args.action == "sign-test":
        if not args.archive.name.startswith("LUNA-local-test-"):
            parser.error("One-time keys are only for local test packages.")
        private = Ed25519PrivateKey.generate()
        public = private.public_key()
        args.public_key.write_bytes(public.public_bytes(
            serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
        public = read_public(args.public_key)
    else:
        private, public = release_keys()
    args.signature.write_bytes(private.sign(args.archive.read_bytes()))
    public.verify(args.signature.read_bytes(), args.archive.read_bytes())
    print("Signed and verified the ZIP with an Ed25519 " +
          ("test key." if args.action == "sign-test" else "release key."))


if __name__ == "__main__":
    try:
        main()
    except InvalidSignature:
        sys.exit("ZIP signature verification failed.")
    except (OSError, ValueError, TypeError, KeyError, UnsupportedAlgorithm) as exc:
        sys.exit(f"Package signature error: {exc}")
