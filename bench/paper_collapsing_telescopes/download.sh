#!/bin/bash
# download.sh plans|results    (run from the repository root)
#
#   plans     the cached query plans, factDB/gen/estimates.db (208 MB download, 5.4 GB unpacked)
#   results   the run the paper reports, bench/results/paper_collapsing_telescopes (18 MB download, 0.8 GB unpacked)
#
# Checks the sha256 of every download and keeps what is already in place. Needs curl, zstd and tar.
set -euo pipefail
URL=https://db.in.tum.de/~lehner/papers
[ -f bench/paper_collapsing_telescopes/download.sh ] || { echo "run this from the repository root"; exit 2; }
for t in curl zstd tar sha256sum; do command -v $t > /dev/null || { echo "MISSING: command $t"; exit 1; }; done

# fetch <file name> <sha256> <target>
fetch() {
   echo "download $URL/$1"
   curl -fSL --retry 3 "$URL/$1" -o "$3"
   echo "$2  $3" | sha256sum -c --quiet - || { rm -f "$3"; echo "FAILED: wrong checksum of $1"; exit 1; }
}

case ${1:-} in
   plans)
      db=factDB/gen/estimates.db
      sha=f815e7b52c8690cf157ab75a3377a3cec5723dfd8ee5063125b7218464ccfca0   # of the unpacked file
      if [ -s $db ]; then
         if echo "$sha  $db" | sha256sum -c --status -; then echo "$db: present"
         else echo "WARNING: $db is not the file the paper used; to get that one, move yours away and run this again"; fi
         exit 0
      fi
      fetch collapsing-telescopes-estimates.db.zst 3fb7dea4bda4545bf8c8ac3ae715aa234a59824fe0336f368e97484b9e88fdcd $db.zst
      # Unpacked under another name, so that an interrupted run leaves no incomplete database behind.
      zstd -dqf $db.zst -o $db.part
      echo "$sha  $db.part" | sha256sum -c --quiet -
      mv $db.part $db; rm $db.zst
      echo "$db: ready" ;;
   results)
      dir=bench/results/paper_collapsing_telescopes
      if [ -e $dir ]; then echo "$dir: present"; exit 0; fi
      mkdir -p bench/results
      fetch collapsing-telescopes-results.tar.zst 69b365320d668027aa41e7c809f0d62da45aac328e2c5e90ee0f466d2c428204 $dir.tar.zst
      rm -rf $dir.part; mkdir $dir.part
      zstd -dqc $dir.tar.zst | tar -xf - -C $dir.part --strip-components=1
      mv $dir.part $dir; rm $dir.tar.zst
      echo "$dir: ready" ;;
   *) sed -n '2,7p' "$0"; exit 2 ;;
esac
