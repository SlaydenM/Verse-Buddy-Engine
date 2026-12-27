import numpy as np
from transformers import AutoTokenizer

tokenizer = AutoTokenizer.from_pretrained("distilbert-base-uncased")

def align_features(words, word_floats, max_len=64):
    """
    words: list of strings, e.g., ["You", "are", "leaving"]
    word_floats: np.array of shape (num_words, 10)
    """
    encoding = tokenizer(
        words,
        is_split_into_words=True,
        padding="max_length",
        truncation=True,
        max_length=max_len,
        return_tensors="np"
    )
    
    aligned_floats = np.zeros((max_len, 10), dtype=np.float32)
    word_ids = encoding.word_ids(batch_index=0)
    
    for token_idx, word_idx in enumerate(word_ids):
        if word_idx is not None:  # Ignore [CLS], [SEP], [PAD]
            aligned_floats[token_idx] = word_floats[word_idx]
            
    return encoding["input_ids"][0], encoding["attention_mask"][0], aligned_floats

if __name__ == "__main__":
    words = ["You", "are", "leaving"]
    word_floats = np.random.rand(3, 10)
    align_features(words, word_floats)
    
    print("Input:", words)
    print("Floats:", word_floats)
    print("Aligned features:")
    print(align_features(words, word_floats))