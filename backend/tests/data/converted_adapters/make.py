"""Makes the reference files in this folder with llama.cpp's own converter.

    python make.py <llama.cpp source folder>

Needs PyTorch and Transformers. The tests only read the results, so run this again only for a new model
family or a new llama.cpp. Last run with the llama.cpp bundled in llama-cpp-python 0.3.35.
"""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np
from safetensors.numpy import save_file

HIDDEN, HEADS, KV_HEADS, INNER, RANK = 16, 4, 2, 24, 2
HEAD = HIDDEN // HEADS
FAMILIES = {
    "llama": ("LlamaForCausalLM", "llama"), "mistral": ("MistralForCausalLM", "mistral"),
    "qwen2": ("Qwen2ForCausalLM", "qwen2"), "qwen3": ("Qwen3ForCausalLM", "qwen3"),
    "gemma2": ("Gemma2ForCausalLM", "gemma2"), "gemma3": ("Gemma3ForCausalLM", "gemma3_text"),
    "phi3": ("Phi3ForCausalLM", "phi3"),
}
SEPARATE = {   # part -> (inputs, outputs)
    "self_attn.q_proj": (HIDDEN, HIDDEN), "self_attn.k_proj": (HIDDEN, HEAD * KV_HEADS),
    "self_attn.v_proj": (HIDDEN, HEAD * KV_HEADS), "self_attn.o_proj": (HIDDEN, HIDDEN),
    "mlp.gate_proj": (HIDDEN, INNER), "mlp.up_proj": (HIDDEN, INNER), "mlp.down_proj": (INNER, HIDDEN),
}
JOINED = {
    "self_attn.qkv_proj": (HIDDEN, HIDDEN + 2 * HEAD * KV_HEADS), "self_attn.o_proj": (HIDDEN, HIDDEN),
    "mlp.gate_up_proj": (HIDDEN, 2 * INNER), "mlp.down_proj": (INNER, HIDDEN),
}


def main(llama_cpp: Path) -> None:
    for seed, (name, (architecture, model_type)) in enumerate(FAMILIES.items()):
        folder = Path(__file__).parent / name
        folder.mkdir(exist_ok=True)
        random = np.random.default_rng(seed)
        parts = JOINED if name == "phi3" else SEPARATE
        tensors = {}
        for part, (inputs, outputs) in parts.items():
            key = f"base_model.model.model.layers.0.{part}"
            tensors[key + ".lora_A.weight"] = random.standard_normal((RANK, inputs), dtype=np.float32)
            tensors[key + ".lora_B.weight"] = random.standard_normal((outputs, RANK), dtype=np.float32)
        save_file(tensors, folder / "adapter_model.safetensors")
        (folder / "adapter_config.json").write_text(json.dumps({
            "peft_type": "LORA", "r": RANK, "lora_alpha": 6, "bias": "none", "init_lora_weights": True,
            "target_modules": [part.split(".")[1] for part in parts]}, indent=1) + "\n", encoding="utf-8")
        with tempfile.TemporaryDirectory() as base:
            (Path(base) / "config.json").write_text(json.dumps({
                "architectures": [architecture], "model_type": model_type, "hidden_size": HIDDEN,
                "num_attention_heads": HEADS, "num_key_value_heads": KV_HEADS, "head_dim": HEAD,
                "intermediate_size": INNER, "num_hidden_layers": 1, "vocab_size": 32, "rms_norm_eps": 1e-6,
                "max_position_embeddings": 64, "original_max_position_embeddings": 64, "rope_theta": 10000.0,
                "sliding_window": 32, "query_pre_attn_scalar": HEAD}), encoding="utf-8")
            subprocess.run([sys.executable, str(llama_cpp / "convert_lora_to_gguf.py"), str(folder), "--base", base,
                            "--outtype", "f32", "--outfile", str(folder / "expected.gguf")], check=True)


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve())
