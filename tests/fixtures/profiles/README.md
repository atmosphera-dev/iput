# Released iPut profiles

| Fixture | Release source commit |
| --- | --- |
| 0.1.0 | `be28ae8561bf4f0347b8ea295c10612258e1c23c` |
| 0.1.1 | `830122a3bf19b6692af06f46e2918806c254b174` |
| 0.1.2 | `db1467962aafe84b039e13c43ae578c0269d9f57` |
| 0.1.3 | `521a028230e93b3bc8c69b075bbc6fb89aba7248` |

These profiles use synthetic data in the shapes written by `daemon/settings.cpp`,
`daemon/device-object.cpp`, and `daemon/work.cpp` at the listed commits.
The library schema is identical across the four tags (`core/library/library_index.cpp`);
its `video_kind` column stores `32` for legacy music videos and `2` for movies.
The legacy music-videos folder includes a song and a playlist. All referenced
originals are offline; no physical iPod or private media is needed.

The test copies the JSON and database into separate XDG directories for each
profile. It relocates only `StagingPath` into the scratch tree, without adding
or changing any keys in the released fixture.
