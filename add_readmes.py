from pathlib import Path

def add_readmes(root_dir: str | Path) -> None:
    root = Path(root_dir)
    
    # Collect the root directory itself plus all nested subdirectories
    all_dirs = [root] + [p for p in root.rglob("*") if p.is_dir()]
    
    for folder in all_dirs:
        # Check if there are any files directly inside this folder
        has_files = any(item.is_file() for item in folder.iterdir())
        
        if not has_files:
            readme_path = folder / "README.md"
            readme_path.touch()
            print(f"Created: {readme_path}")

if __name__ == "__main__":
    # Replace "." with your target folder path, e.g., r"C:\path\to\folder"
    add_readmes(r"C:\Users\maks\catena")
