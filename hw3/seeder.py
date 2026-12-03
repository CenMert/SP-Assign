import random
import string

random.seed(344)

# get input for words and floors
N = int(input("Enter the number of words to generate: "))
FLOORS = int(input("Enter the number of floors: "))

def rand_word():
    L = random.randint(4, 12)
    return ''.join(random.choice(string.ascii_lowercase) for _ in range(L))

with open("sample_input_big.txt", "w") as f:
    f.flush()
    for i in range(N):
        wid = 2001 + i
        word = rand_word()
        floor = random.randint(0, FLOORS - 1)
        f.write(f"{wid} {word} {floor}\n")