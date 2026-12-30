"""从固定 CoreS3 提交导出配套的三个源码目录，不拉产品子模块或固件。"""
import argparse
from pathlib import Path
import subprocess
import tempfile

COMMIT = "eb9b34bdd1524a1f00d42f1430986d26010ab76e"
REPO = "https://github.com/cubeeAi/cubee-ai-cores3.git"
DEST = Path(__file__).resolve().parents[1] / "components/cubee_rtc/vendor" / COMMIT


def prepare(repo):
    """支持离线 Git 仓库。临时目录内完成导出，避免中断后留下半套依赖。"""
    if DEST.is_dir():
        return
    DEST.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=DEST.parent) as work:
        if not repo:
            repo = Path(work) / "source"
            subprocess.run(["git", "init", "--bare", repo], check=True)
            subprocess.run(["git", "-C", repo, "fetch", "--depth=1", REPO, COMMIT], check=True)
        archive = Path(work) / "media.tar"
        subprocess.run(["git", "-C", repo, "archive", "-o", archive, COMMIT,
                        "third_party/livekit", "third_party/av_render",
                        "third_party/media_lib_utils"], check=True)
        subprocess.run(["tar", "-xf", archive, "-C", work], check=True)
        (Path(work) / "third_party").rename(DEST)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", type=Path, help="本地 cubee-ai-cores3 仓库")
    prepare(parser.parse_args().repo)
