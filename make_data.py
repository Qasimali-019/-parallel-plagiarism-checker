import random, os, string

random.seed(1)
os.makedirs("data", exist_ok=True)

# a vocabulary of 1500 made-up words
vocab = []
for _ in range(1500):
    length = random.randint(3, 9)
    vocab.append("".join(random.choice(string.ascii_lowercase) for _ in range(length)))

# NUM_FILES = 200
# WORDS_PER_FILE = 1000
NUM_FILES = 400
WORDS_PER_FILE = 3000

docs = []
for i in range(NUM_FILES):
    docs.append([random.choice(vocab) for _ in range(WORDS_PER_FILE)])

# plant 10 copies: file 100+k is a copy of file k with 10% of words changed
answer = open("answer.txt", "w")
for k in range(10):
    copy = list(docs[k])
    for pos in range(WORDS_PER_FILE):
        if random.random() < 0.10:
            copy[pos] = random.choice(vocab)
    docs[100 + k] = copy
    answer.write("doc_%03d.txt vs doc_%03d.txt\n" % (k, 100 + k))
answer.close()

# write the files (12 words per line)
for i in range(NUM_FILES):
    f = open("data/doc_%03d.txt" % i, "w")
    words = docs[i]
    for start in range(0, len(words), 12):
        f.write(" ".join(words[start:start + 12]) + "\n")
    f.close()

print("made", NUM_FILES, "files in data/")